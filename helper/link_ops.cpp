#include "link_ops.h"
#include "ui.h"

#include <cerrno>
#include <functional>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

static const int kMaxRenameAttempts = 50;

static QString pickedSourcesFile()
{
    const QByteArray overridePath = qgetenv("DOLPHIN_LINK_SOURCES_FILE");
    if (!overridePath.isEmpty())
        return QString::fromLocal8Bit(overridePath);
    return QDir::homePath() + QStringLiteral("/.cache/dolphin-link-extension/picked_sources.json");
}

static QStringList loadSources()
{
    QFile file(pickedSourcesFile());
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return QJsonDocument::fromJson(file.readAll()).object().value(QLatin1String("sources")).toVariant().toStringList();
}

static void saveSources(const QStringList &sources)
{
    QDir().mkpath(QFileInfo(pickedSourcesFile()).absolutePath());
    QJsonObject obj;
    obj.insert(QStringLiteral("sources"), QJsonArray::fromStringList(sources));
    QFile file(pickedSourcesFile());
    if (file.open(QIODevice::WriteOnly | QIODevice::Truncate))
        file.write(QJsonDocument(obj).toJson());
}

static void clearSources()
{
    QFile::remove(pickedSourcesFile());
}

QString candidateLeafName(const QString &sourceName, const QString &kind, int attempt, bool splitExtension)
{
    if (attempt == 0)
        return sourceName;
    QString stem = sourceName;
    QString suffix;
    const int dot = sourceName.lastIndexOf(QLatin1Char('.'));
    if (splitExtension && dot > 0) {
        stem = sourceName.left(dot);
        suffix = sourceName.mid(dot);
    }
    if (attempt == 1)
        return stem + QStringLiteral(" - ") + kind + suffix;
    return stem + QStringLiteral(" - %1 (%2)%3").arg(kind).arg(attempt).arg(suffix);
}

static QString createWithRename(const QString &parent, const QString &sourceName, const QString &kind,
                                bool splitExtension, const std::function<bool(const QString &)> &create)
{
    for (int attempt = 0; attempt <= kMaxRenameAttempts; ++attempt) {
        const QString dest = parent + QLatin1Char('/') + candidateLeafName(sourceName, kind, attempt, splitExtension);
        if (create(dest))
            return dest;
        if (errno != EEXIST)
            break;
    }
    return {};
}

bool pickLinkSource(const QStringList &paths)
{
    if (paths.isEmpty())
        return false;
    QStringList valid;
    for (const QString &p : paths) {
        const QFileInfo info(p);
        if (!info.exists() && !info.isSymLink()) {
            ui::errorDialog(QStringLiteral("Pick Link Source"), QStringLiteral("Path does not exist: %1").arg(p));
            return false;
        }
        valid << info.absoluteFilePath();
    }
    saveSources(valid);
    ui::notify(QStringLiteral("Link Source Picked"),
               QStringLiteral("Picked %1 item(s) as link source").arg(valid.size()), QStringLiteral("edit-link"));
    return true;
}

bool cancelLinkCreation()
{
    if (loadSources().isEmpty()) {
        ui::infoDialog(QStringLiteral("Cancel Link Creation"), QStringLiteral("No active pick operation to cancel."));
        return false;
    }
    clearSources();
    ui::notify(QStringLiteral("Link Creation Cancelled"), QStringLiteral("Pick operation cancelled"),
               QStringLiteral("edit-delete"));
    return true;
}

static bool writableDir(const QString &path)
{
    return access(QFile::encodeName(path).constData(), W_OK) == 0;
}

bool dropHardlink(const QString &targetDir)
{
    const QStringList sources = loadSources();
    if (sources.isEmpty()) {
        ui::errorDialog(QStringLiteral("Drop Hardlink"), QStringLiteral("No link source picked. Pick a source first."));
        return false;
    }
    const QFileInfo target(targetDir);
    if (!target.isDir() || !writableDir(target.absoluteFilePath())) {
        ui::errorDialog(QStringLiteral("Drop Hardlink"), QStringLiteral("Target is not a valid directory: %1").arg(targetDir));
        return false;
    }
    QStringList created;
    QStringList failed;
    for (const QString &source : sources) {
        const QFileInfo info(source);
        if (info.isSymLink() || !info.isFile()) {
            failed << source + QStringLiteral(": cannot hardlink this source");
            continue;
        }
        const QString dest = createWithRename(
            target.absoluteFilePath(), info.fileName(), QStringLiteral("Hardlink"), !info.isDir(),
            [&](const QString &path) { return ::link(QFile::encodeName(source).constData(), QFile::encodeName(path).constData()) == 0; });
        if (dest.isEmpty())
            failed << source;
        else
            created << dest;
    }
    if (created.size() == 1)
        ui::notify(QStringLiteral("Hardlink Created"), QStringLiteral("Created: %1").arg(created[0]),
                   QStringLiteral("edit-link"));
    else if (created.size() > 1)
        ui::notify(QStringLiteral("Hardlinks Created"), QStringLiteral("Created %1 hardlink(s)").arg(created.size()),
                   QStringLiteral("edit-link"));
    if (!failed.isEmpty()) {
        ui::errorDialog(QStringLiteral("Hardlink Errors"), failed.join(QLatin1Char('\n')));
        saveSources(failed);
    } else {
        clearSources();
    }
    return !created.isEmpty();
}

bool dropSymlink(const QString &targetDir, bool relative)
{
    const QStringList sources = loadSources();
    if (sources.isEmpty()) {
        ui::errorDialog(QStringLiteral("Drop Symlink"), QStringLiteral("No link source picked. Pick a source first."));
        return false;
    }
    const QFileInfo target(targetDir);
    if (!target.isDir() || !writableDir(target.absoluteFilePath())) {
        ui::errorDialog(QStringLiteral("Drop Symlink"), QStringLiteral("Target is not a valid directory: %1").arg(targetDir));
        return false;
    }
    QStringList created;
    QStringList failed;
    for (const QString &source : sources) {
        const QFileInfo info(source);
        QString linkValue = source;
        if (relative)
            linkValue = QDir(target.absoluteFilePath()).relativeFilePath(info.absoluteFilePath());
        const QString dest = createWithRename(
            target.absoluteFilePath(), info.fileName(), QStringLiteral("Symlink"), !info.isDir(),
            [&](const QString &path) {
                return ::symlink(QFile::encodeName(linkValue).constData(), QFile::encodeName(path).constData()) == 0;
            });
        if (dest.isEmpty())
            failed << source;
        else
            created << dest;
    }
    if (created.size() == 1)
        ui::notify(QStringLiteral("Symlink Created"), QStringLiteral("Created: %1").arg(created[0]),
                   QStringLiteral("edit-link"));
    else if (created.size() > 1)
        ui::notify(QStringLiteral("Symlinks Created"), QStringLiteral("Created %1 symlink(s)").arg(created.size()),
                   QStringLiteral("edit-link"));
    if (!failed.isEmpty()) {
        ui::errorDialog(QStringLiteral("Symlink Errors"), failed.join(QLatin1Char('\n')));
        saveSources(failed);
    } else {
        clearSources();
    }
    return !created.isEmpty();
}

static bool copyTreeHardlink(const QString &source, const QString &dest)
{
    QDir().mkpath(dest);
    QDir src(source);
    const auto entries = src.entryInfoList(QDir::NoDotAndDotDot | QDir::AllEntries);
    for (const QFileInfo &entry : entries) {
        const QString out = dest + QLatin1Char('/') + entry.fileName();
        if (QFileInfo(entry.absoluteFilePath()) == QFileInfo(dest))
            continue;
        if (entry.isSymLink()) {
            if (::symlink(QFile::encodeName(entry.symLinkTarget()).constData(), QFile::encodeName(out).constData()) != 0)
                return false;
        } else if (entry.isDir()) {
            if (!copyTreeHardlink(entry.absoluteFilePath(), out))
                return false;
        } else if (::link(QFile::encodeName(entry.absoluteFilePath()).constData(), QFile::encodeName(out).constData()) != 0) {
            return false;
        }
    }
    return true;
}

bool hardlinkClone(const QString &sourceDir, const QString &targetDir)
{
    const QFileInfo source(sourceDir);
    if (!source.isDir()) {
        ui::errorDialog(QStringLiteral("Hardlink Clone"), QStringLiteral("Source is not a valid directory: %1").arg(sourceDir));
        return false;
    }
    const QFileInfo target(targetDir);
    const QString clone = createWithRename(
        target.absolutePath(), target.fileName(), QStringLiteral("Hardlink Clone"), false,
        [](const QString &path) { return QDir().mkdir(path); });
    if (clone.isEmpty() || !copyTreeHardlink(source.absoluteFilePath(), clone)) {
        ui::errorDialog(QStringLiteral("Hardlink Clone"), QStringLiteral("Clone failed"));
        QDir(clone).removeRecursively();
        return false;
    }
    ui::notify(QStringLiteral("Hardlink Clone Created"), QFileInfo(clone).fileName(), QStringLiteral("folder"));
    return true;
}

static QString readRawSymlinkTarget(const QString &path)
{
    const QByteArray encodedPath = QFile::encodeName(path);
    struct stat st{};
    size_t bufSize = 256;
    if (::lstat(encodedPath.constData(), &st) == 0 && S_ISLNK(st.st_mode) && st.st_size > 0)
        bufSize = static_cast<size_t>(st.st_size) + 1;
    for (int i = 0; i < 6; ++i) {
        QByteArray buf(static_cast<qsizetype>(bufSize), '\0');
        const ssize_t len = ::readlink(encodedPath.constData(), buf.data(), bufSize);
        if (len < 0)
            return {};
        if (static_cast<size_t>(len) < bufSize)
            return QFile::decodeName(buf.left(len));
        bufSize *= 2;
    }
    return {};
}

static bool copyTreeSymlink(const QString &source, const QString &dest, const QString &destRootCanonical, bool relative)
{
    if (!QDir().mkpath(dest))
        return false;
    QDir src(source);
    const auto entries = src.entryInfoList(QDir::NoDotAndDotDot | QDir::AllEntries | QDir::Hidden | QDir::System);
    for (const QFileInfo &entry : entries) {
        const QString entryPath = entry.absoluteFilePath();
        if (!entry.isSymLink() && !destRootCanonical.isEmpty() && entry.canonicalFilePath() == destRootCanonical)
            continue;
        const QString out = dest + QLatin1Char('/') + entry.fileName();
        if (entry.isSymLink() || !entry.isDir()) {
            const QString linkValue = relative ? QDir(dest).relativeFilePath(entryPath) : entryPath;
            if (::symlink(QFile::encodeName(linkValue).constData(), QFile::encodeName(out).constData()) != 0)
                return false;
        } else {
            if (!copyTreeSymlink(entryPath, out, destRootCanonical, relative))
                return false;
        }
    }
    return true;
}

bool symlinkClone(const QString &sourceDir, const QString &targetDir, bool relative)
{
    const QFileInfo source(sourceDir);
    if (!source.isDir()) {
        ui::errorDialog(QStringLiteral("Symlink Clone"), QStringLiteral("Source is not a valid directory: %1").arg(sourceDir));
        return false;
    }
    const QFileInfo target(targetDir);
    const QString clone = createWithRename(
        target.absolutePath(), target.fileName(), QStringLiteral("Symlink Clone"), false,
        [](const QString &path) { return ::mkdir(QFile::encodeName(path).constData(), 0755) == 0; });
    const QString cloneCanonical = clone.isEmpty() ? QString() : QFileInfo(clone).canonicalFilePath();
    if (clone.isEmpty() || !copyTreeSymlink(source.absoluteFilePath(), clone, cloneCanonical, relative)) {
        ui::errorDialog(QStringLiteral("Symlink Clone"), QStringLiteral("Clone failed"));
        if (!clone.isEmpty())
            QDir(clone).removeRecursively();
        return false;
    }
    ui::notify(QStringLiteral("Symlink Clone Created"), QFileInfo(clone).fileName(), QStringLiteral("folder"));
    return true;
}

static bool copyFileContents(const QString &sourcePath, QFile &destFile)
{
    QFile srcFile(sourcePath);
    if (!srcFile.open(QIODevice::ReadOnly))
        return false;
    char buf[65536];
    while (!srcFile.atEnd()) {
        const qint64 n = srcFile.read(buf, sizeof(buf));
        if (n < 0)
            return false;
        if (n == 0)
            break;
        if (destFile.write(buf, n) != n)
            return false;
    }
    if (!destFile.flush())
        return false;
    destFile.setPermissions(srcFile.permissions());
    return true;
}

static bool copyFileExclusive(const QString &sourcePath, const QString &destPath)
{
    const int fd = ::open(QFile::encodeName(destPath).constData(), O_WRONLY | O_CREAT | O_EXCL, 0644);
    if (fd < 0)
        return false;
    QFile destFile;
    if (!destFile.open(fd, QIODevice::WriteOnly, QFileDevice::AutoCloseHandle)) {
        const int savedErrno = errno;
        ::close(fd);
        QFile::remove(destPath);
        errno = savedErrno;
        return false;
    }
    const bool ok = copyFileContents(sourcePath, destFile);
    const int savedErrno = errno;
    destFile.close();
    if (!ok) {
        QFile::remove(destPath);
        errno = savedErrno;
    }
    return ok;
}

static bool copyTreeSmart(const QString &sourceRoot, const QString &destRoot, const QString &destRootCanonical,
                          const QString &sourceDir, const QString &destDir)
{
    if (!QDir().mkpath(destDir))
        return false;
    const QString rootCanonical = QFileInfo(sourceRoot).canonicalFilePath();
    const auto entries = QDir(sourceDir).entryInfoList(QDir::NoDotAndDotDot | QDir::AllEntries | QDir::Hidden | QDir::System);
    for (const QFileInfo &entry : entries) {
        const QString entryPath = entry.absoluteFilePath();
        if (!entry.isSymLink() && !destRootCanonical.isEmpty() && entry.canonicalFilePath() == destRootCanonical)
            continue;
        const QString out = destDir + QLatin1Char('/') + entry.fileName();
        if (entry.isSymLink()) {
            const QString rawTarget = readRawSymlinkTarget(entryPath);
            if (rawTarget.isEmpty())
                return false;
            QString newTarget = rawTarget;
            const bool isAbs = QFileInfo(rawTarget).isAbsolute();
            const QString resolved = QDir::cleanPath(isAbs ? rawTarget : QDir(entry.absolutePath()).absoluteFilePath(rawTarget));
            if (!rootCanonical.isEmpty()
                && (resolved == rootCanonical || resolved.startsWith(rootCanonical + QLatin1Char('/')))) {
                const QString relFromRoot = QDir(rootCanonical).relativeFilePath(resolved);
                const QString newAbs = relFromRoot.isEmpty() || relFromRoot == QLatin1String(".")
                    ? destRoot
                    : QDir::cleanPath(QDir(destRoot).absoluteFilePath(relFromRoot));
                newTarget = isAbs ? newAbs : QDir(destDir).relativeFilePath(newAbs);
            } else if (!isAbs) {
                newTarget = QDir(destDir).relativeFilePath(resolved);
            }
            if (::symlink(QFile::encodeName(newTarget).constData(), QFile::encodeName(out).constData()) != 0)
                return false;
        } else if (entry.isDir()) {
            if (!copyTreeSmart(sourceRoot, destRoot, destRootCanonical, entryPath, out))
                return false;
        } else {
            if (!copyFileExclusive(entryPath, out))
                return false;
        }
    }
    const QFile::Permissions srcPerms = QFileInfo(sourceDir).permissions();
    QFile::setPermissions(destDir, srcPerms);
    return true;
}

bool smartCopy(const QString &source, const QString &targetDir)
{
    const QFileInfo src(source);
    const QFileInfo target(targetDir);
    if (!target.isDir()) {
        ui::errorDialog(QStringLiteral("Smart Copy"), QStringLiteral("Target is not a valid directory: %1").arg(targetDir));
        return false;
    }
    struct stat srcStat{};
    if (::lstat(QFile::encodeName(src.absoluteFilePath()).constData(), &srcStat) != 0) {
        ui::errorDialog(QStringLiteral("Smart Copy"), QStringLiteral("Source does not exist: %1").arg(source));
        return false;
    }
    if (S_ISDIR(srcStat.st_mode)) {
        const QString dest = createWithRename(
            target.absoluteFilePath(), src.fileName(), QStringLiteral("Smart Copy"), false,
            [](const QString &path) { return ::mkdir(QFile::encodeName(path).constData(), 0755) == 0; });
        const QString destCanonical = dest.isEmpty() ? QString() : QFileInfo(dest).canonicalFilePath();
        if (dest.isEmpty() || !copyTreeSmart(src.absoluteFilePath(), dest, destCanonical, src.absoluteFilePath(), dest)) {
            ui::errorDialog(QStringLiteral("Smart Copy"), QStringLiteral("Copy failed"));
            if (!dest.isEmpty())
                QDir(dest).removeRecursively();
            return false;
        }
        ui::notify(QStringLiteral("Smart Copy Created"), QFileInfo(dest).fileName(), QStringLiteral("folder"));
        return true;
    }
    if (!S_ISREG(srcStat.st_mode) && !S_ISLNK(srcStat.st_mode)) {
        ui::errorDialog(QStringLiteral("Smart Copy"), QStringLiteral("Unsupported source file type: %1").arg(source));
        return false;
    }
    const bool split = true;
    const QString dest = createWithRename(
        target.absoluteFilePath(), src.fileName(), QStringLiteral("Smart Copy"), split,
        [&](const QString &path) {
            if (S_ISLNK(srcStat.st_mode)) {
                const QString rawTarget = readRawSymlinkTarget(src.absoluteFilePath());
                if (rawTarget.isEmpty())
                    return false;
                return ::symlink(QFile::encodeName(rawTarget).constData(), QFile::encodeName(path).constData()) == 0;
            }
            return copyFileExclusive(src.absoluteFilePath(), path);
        });
    if (dest.isEmpty()) {
        ui::errorDialog(QStringLiteral("Smart Copy"), QStringLiteral("Copy failed"));
        return false;
    }
    ui::notify(QStringLiteral("Smart Copy Created"), QFileInfo(dest).fileName(), QStringLiteral("folder"));
    return true;
}

QStringList enumerateHardlinks(const QString &path)
{
    const QFileInfo info(path);
    struct stat targetStat{};
    if (::lstat(QFile::encodeName(info.absoluteFilePath()).constData(), &targetStat) != 0
        || !S_ISREG(targetStat.st_mode)) {
        return {};
    }
    QStringList siblings;
    const QString selfPath = info.absoluteFilePath();
    QDirIterator it(info.absolutePath(), QDir::Files | QDir::Hidden | QDir::System, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        it.next();
        const QString candidate = it.fileInfo().absoluteFilePath();
        if (candidate == selfPath)
            continue;
        struct stat st{};
        if (::lstat(QFile::encodeName(candidate).constData(), &st) != 0 || !S_ISREG(st.st_mode))
            continue;
        if (st.st_dev == targetStat.st_dev && st.st_ino == targetStat.st_ino) {
            siblings << candidate;
            if (siblings.size() >= 100)
                break;
        }
    }
    siblings.sort();
    return siblings;
}

void showHardlinkProperties(const QString &path)
{
    const QFileInfo info(path);
    struct stat st{};
    if (::lstat(QFile::encodeName(info.absoluteFilePath()).constData(), &st) != 0) {
        ui::errorDialog(QStringLiteral("Link Properties"), QStringLiteral("File does not exist: %1").arg(path));
        return;
    }
    const QString escapedPath = info.absoluteFilePath().toHtmlEscaped();
    QString msg;
    if (S_ISLNK(st.st_mode)) {
        const bool broken = !QFileInfo(path).exists();
        const QString rawTarget = readRawSymlinkTarget(info.absoluteFilePath()).toHtmlEscaped();
        msg = QStringLiteral("<b>Symbolic Link</b><br><br>Path: %1<br>Target: %2<br>Status: %3<br>Inode: %4<br>Links: %5")
                  .arg(escapedPath, rawTarget,
                       broken ? QStringLiteral("Broken") : QStringLiteral("Valid"))
                  .arg(static_cast<qulonglong>(st.st_ino))
                  .arg(static_cast<qulonglong>(st.st_nlink));
    } else if (S_ISREG(st.st_mode)) {
        msg = QStringLiteral("<b>Regular File</b><br><br>Path: %1<br>Inode: %2<br>Hardlinks: %3")
                  .arg(escapedPath)
                  .arg(static_cast<qulonglong>(st.st_ino))
                  .arg(static_cast<qulonglong>(st.st_nlink));
    } else if (S_ISDIR(st.st_mode)) {
        msg = QStringLiteral("<b>Directory</b><br><br>Path: %1<br>Inode: %2<br>Links: %3")
                  .arg(escapedPath)
                  .arg(static_cast<qulonglong>(st.st_ino))
                  .arg(static_cast<qulonglong>(st.st_nlink));
    } else {
        msg = QStringLiteral("<b>Special File</b><br><br>Path: %1<br>Inode: %2<br>Links: %3")
                  .arg(escapedPath)
                  .arg(static_cast<qulonglong>(st.st_ino))
                  .arg(static_cast<qulonglong>(st.st_nlink));
    }
    ui::infoDialog(QStringLiteral("Link Properties"), msg, 600, 400);
}

bool dropAs(const QString &targetDir, const QString &dropType, bool relative)
{
    const QStringList sources = loadSources();
    if (sources.isEmpty()) {
        ui::errorDialog(QStringLiteral("Drop As"), QStringLiteral("No link source picked. Pick a source first."));
        return false;
    }
    if (dropType == QLatin1String("hardlink"))
        return dropHardlink(targetDir);
    if (dropType == QLatin1String("symlink"))
        return dropSymlink(targetDir, relative);
    if (dropType == QLatin1String("hardlink-clone")) {
        if (sources.size() != 1)
            return false;
        const bool ok = hardlinkClone(sources[0], targetDir + QLatin1Char('/') + QFileInfo(sources[0]).fileName());
        if (ok)
            clearSources();
        return ok;
    }
    if (dropType == QLatin1String("symlink-clone")) {
        if (sources.size() != 1)
            return false;
        const bool ok = symlinkClone(sources[0], targetDir + QLatin1Char('/') + QFileInfo(sources[0]).fileName(), relative);
        if (ok)
            clearSources();
        return ok;
    }
    if (dropType == QLatin1String("smart-copy")) {
        if (sources.size() != 1)
            return false;
        const bool ok = smartCopy(sources[0], targetDir);
        if (ok)
            clearSources();
        return ok;
    }
    ui::errorDialog(QStringLiteral("Drop As"), QStringLiteral("Unknown drop type: %1").arg(dropType));
    return false;
}
