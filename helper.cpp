#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileDevice>
#include <QFileInfo>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QStringList>
#include <QTextStream>

#include "common.h"

#include <algorithm>
#include <unistd.h>

namespace {
using ExecutableResolution::resolveExecutable;
using LocaleValidation::isSafeLocaleGenLine;
using LocaleValidation::isSafeLocaleToken;
using LocaleValidation::localeCategories;
using LocaleValidation::localeGenKey;
using LocaleValidation::parseLocaleAssignment;

bool fail(const QString &message)
{
    QTextStream(stderr) << message << Qt::endl;
    return false;
}

QString resolveWritablePath(const QString &path)
{
    QFileInfo info(path);
    if (info.isSymLink()) {
        return info.symLinkTarget();
    }
    return path;
}

bool readLines(const QString &path, QStringList &lines, bool missingOk = false)
{
    lines.clear();
    const QString resolvedPath = resolveWritablePath(path);
    QFile file(resolvedPath);
    if (!file.exists()) {
        return missingOk ? true : fail(QObject::tr("Missing file: %1").arg(resolvedPath));
    }
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return fail(QObject::tr("Could not open %1").arg(resolvedPath));
    }

    QTextStream in(&file);
    while (!in.atEnd()) {
        lines.append(in.readLine());
    }
    return true;
}

bool writeFileAtomic(const QString &path, const QByteArray &data)
{
    const QString resolvedPath = resolveWritablePath(path);
    QSaveFile file(resolvedPath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return fail(QObject::tr("Could not open %1 for writing").arg(resolvedPath));
    }
    if (file.write(data) != data.size()) {
        return fail(QObject::tr("Could not write %1").arg(resolvedPath));
    }
    if (!file.commit()) {
        return fail(QObject::tr("Could not commit %1").arg(resolvedPath));
    }
    QFile::setPermissions(resolvedPath, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ReadGroup
                                            | QFileDevice::ReadOther);
    return true;
}

bool writeLinesAtomic(const QString &path, const QStringList &lines)
{
    QByteArray data;
    for (const QString &line : lines) {
        data += line.toUtf8();
        data += '\n';
    }
    return writeFileAtomic(path, data);
}

bool runExternal(const QString &program, const QStringList &arguments)
{
    QProcess process;
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert("LC_ALL", "C.UTF-8");
    process.setProcessEnvironment(env);
    process.setProcessChannelMode(QProcess::ForwardedChannels);
    process.start(resolveExecutable(program), arguments);
    if (!process.waitForStarted()) {
        return fail(QObject::tr("Could not start %1").arg(program));
    }
    process.closeWriteChannel();
    if (!process.waitForFinished(-1)) {
        return fail(QObject::tr("Could not finish %1").arg(program));
    }
    return process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0;
}

#ifndef MX_LOCALE_ARCH
bool migrateSplitLocaleFiles()
{
    const QFileInfo legacy(Paths::defaultLocale);
    const QFileInfo modern(QStringLiteral("/etc/locale.conf"));
    if (legacy.isSymLink() || !legacy.isFile() || modern.isSymLink() || !modern.isFile()) {
        return true;
    }
    return runExternal(QDir(Paths::mxLocaleLib).filePath("migrate-locale-files"), {});
}
#endif

bool setLocaleValues(const QStringList &arguments)
{
    if (arguments.size() != 2 || (arguments.at(0) != "LANG" && !localeCategories.contains(arguments.at(0)))
        || !isSafeLocaleToken(arguments.at(1))) {
        return fail(QObject::tr("Invalid locale assignment"));
    }

    const QString assignment = arguments.at(0) + "=" + arguments.at(1);
#ifdef MX_LOCALE_ARCH
    return runExternal("localectl", {"set-locale", assignment});
#else
    return migrateSplitLocaleFiles() && runExternal("update-locale", {assignment});
#endif
}

#ifndef MX_LOCALE_ARCH
bool resetLocaleCategoriesInFile(const QString &path, const QString &lang)
{
    QStringList settings;
    if (!readLines(path, settings, true)) {
        return false;
    }

    static const QRegularExpression assignment(R"(^\s*(?:export\s+)?(LANG|LC_[A-Z_]+)\s*=)");
    bool hasLang = false;
    QStringList updated;
    for (const QString &line : std::as_const(settings)) {
        const auto match = assignment.match(line);
        if (match.hasMatch()) {
            if (match.captured(1) != "LANG") {
                continue;
            }
            hasLang = true;
        }
        updated.append(line);
    }
    if (!hasLang) {
        updated.append("LANG=" + lang);
    }
    return writeLinesAtomic(path, updated);
}
#endif

bool resetSubvariables(const QStringList &arguments)
{
    if (arguments.size() != 1 || !isSafeLocaleToken(arguments.at(0))) {
        return fail(QObject::tr("Invalid locale value"));
    }

#ifdef MX_LOCALE_ARCH
    QStringList localeArguments {"set-locale", "LANG=" + arguments.at(0)};
    for (const QString &category : localeCategories) {
        localeArguments.append(category + '=' + arguments.at(0));
    }
    return runExternal("localectl", localeArguments);
#else
    if (!migrateSplitLocaleFiles()) {
        return false;
    }
    const QString localeConf = QStringLiteral("/etc/locale.conf");
    const QFileInfo legacyFile(Paths::defaultLocale);
    if (!legacyFile.exists() && !legacyFile.isSymLink() && QFile::exists(localeConf)) {
        const QString target = QDir(legacyFile.path()).relativeFilePath(localeConf);
        if (::symlink(target.toLocal8Bit().constData(), Paths::defaultLocale.toLocal8Bit().constData()) != 0) {
            return fail(QObject::tr("Could not create %1").arg(Paths::defaultLocale));
        }
    }

    const QFileInfo modernFile(localeConf);
    if (modernFile.exists() && modernFile.canonicalFilePath() != QFileInfo(Paths::defaultLocale).canonicalFilePath()
        && !resetLocaleCategoriesInFile(localeConf, arguments.at(0))) {
        return false;
    }
    return resetLocaleCategoriesInFile(Paths::defaultLocale, arguments.at(0));
#endif
}

QStringList configuredLocales(const QStringList &settings)
{
    QStringList locales;
    for (const QString &line : settings) {
        QString key;
        QString value;
        if (parseLocaleAssignment(line, key, value) && (key == "LANG" || key.startsWith("LC_"))) {
            locales.append(value);
        }
    }
    return locales;
}

bool filterLocaleGen(const QStringList &arguments)
{
    if (!std::all_of(arguments.cbegin(), arguments.cend(), isSafeLocaleToken)) {
        return fail(QObject::tr("Invalid locale value"));
    }

    QStringList lines;
    if (!readLines(Paths::localeGen, lines)) {
        return false;
    }

    QStringList localeSettings;
    if (!readLines(Paths::defaultLocale, localeSettings, true)) {
        return false;
    }
    const QStringList protectedLocales = configuredLocales(localeSettings) + arguments;

    QStringList updatedLines;
    bool changed = false;

    for (const QString &line : std::as_const(lines)) {
        const QString trimmed = line.trimmed();
        const bool commented = trimmed.startsWith('#');
        const QString body = commented ? trimmed.mid(1).trimmed() : trimmed;
        if (trimmed.isEmpty() || commented
            || std::any_of(protectedLocales.cbegin(), protectedLocales.cend(), [&body](const QString &locale) {
                   return LocaleValidation::localeMatchesGenLine(locale, body);
               })) {
            updatedLines.append(line);
            continue;
        }

        const QString commentedLine = "# " + trimmed;
        updatedLines.append(commentedLine);
        changed |= line != commentedLine;
    }

    return !changed || writeLinesAtomic(Paths::localeGen, updatedLines);
}

bool enableLocale(const QStringList &arguments)
{
    if (arguments.size() != 1 || !isSafeLocaleGenLine(arguments.at(0))) {
        return fail(QObject::tr("Invalid locale value"));
    }

    QStringList lines;
    if (!readLines(Paths::localeGen, lines)) {
        return false;
    }

    const QString entry = arguments.at(0).simplified();
    const QString entryKey = localeGenKey(entry);
    QStringList updatedLines;
    bool found = false;
    bool changed = false;

    for (const QString &line : std::as_const(lines)) {
        const QString trimmed = line.trimmed();
        const bool commented = trimmed.startsWith('#');
        const QString body = commented ? trimmed.mid(1).trimmed() : trimmed;
        if (localeGenKey(body) == entryKey) {
            if (!commented && body.simplified() != entry) {
                // An equivalent spelling is already active. Preserve its output name.
                return true;
            }
            if (!found) {
                updatedLines.append(entry);
                found = true;
                changed |= line != entry;
            } else {
                changed = true;
            }
            continue;
        }
        updatedLines.append(line);
    }

    if (!found) {
        updatedLines.append(entry);
        changed = true;
    }

    return !changed || writeLinesAtomic(Paths::localeGen, updatedLines);
}

bool disableLocale(const QStringList &arguments)
{
    if (arguments.size() != 1 || !isSafeLocaleGenLine(arguments.at(0))) {
        return fail(QObject::tr("Invalid locale value"));
    }

    const QString entry = arguments.at(0).simplified();
    const QString entryKey = localeGenKey(entry);
    QStringList localeGenLines;
    if (!readLines(Paths::localeGen, localeGenLines)) {
        return false;
    }

    QStringList updatedLocaleGen;
    QStringList matchingEntries;
    bool handled = false;
    bool localeGenChanged = false;
    for (const QString &line : std::as_const(localeGenLines)) {
        const QString trimmed = line.trimmed();
        const bool commented = trimmed.startsWith('#');
        const QString body = commented ? trimmed.mid(1).trimmed() : trimmed;
        if (localeGenKey(body) == entryKey) {
            if (!commented) {
                matchingEntries.append(body);
            }
            if (!handled) {
                const QString commentedLine = "# " + entry;
                updatedLocaleGen.append(commentedLine);
                handled = true;
                localeGenChanged |= line != commentedLine;
            } else {
                localeGenChanged = true;
            }
            continue;
        }
        updatedLocaleGen.append(line);
    }

    if (matchingEntries.isEmpty()) {
        matchingEntries.append(entry);
    }

    QStringList localeSettings;
    if (!readLines(Paths::defaultLocale, localeSettings, true)) {
        return false;
    }

    QStringList updatedSettings;
    bool settingsChanged = false;
    for (const QString &line : std::as_const(localeSettings)) {
        QString key;
        QString value;
        if (parseLocaleAssignment(line, key, value) && (key == "LANG" || localeCategories.contains(key) || key == "LC_ALL")
            && LocaleValidation::localeMatchesGenLines(value, matchingEntries)) {
            if (key == "LANG") {
                return fail(QObject::tr("Can't disable locale in use"));
            }
            settingsChanged = true;
            continue;
        }
        updatedSettings.append(line);
    }

    if (localeGenChanged && !writeLinesAtomic(Paths::localeGen, updatedLocaleGen)) {
        return false;
    }
    return !settingsChanged || writeLinesAtomic(Paths::defaultLocale, updatedSettings);
}

bool runLocaleGen(const QStringList &arguments)
{
    if (!arguments.isEmpty()) {
        return fail(QObject::tr("run-locale-gen does not accept arguments"));
    }
    return runExternal("locale-gen", {});
}

bool purgePackages(const QStringList &arguments)
{
    if (arguments.isEmpty()) {
        return true;
    }
    for (const QString &packageName : arguments) {
        if (!ManualPackages::isManualPackageName(packageName)) {
            return fail(QObject::tr("Invalid package name"));
        }
    }

    QStringList purgeArguments {"purge", "-y"};
    purgeArguments += arguments;
    return runExternal("apt-get", purgeArguments);
}

bool resetLocaleGen(const QStringList &arguments)
{
    if (!std::all_of(arguments.cbegin(), arguments.cend(), isSafeLocaleToken)) {
        return fail(QObject::tr("Invalid locale value"));
    }

    QStringList defaults;
    QStringList currentEntries;
    QStringList settings;
    if (!readLines(QDir(Paths::mxLocaleLib).filePath("locale.gen"), defaults)
        || !readLines(Paths::localeGen, currentEntries, true)
        || !readLines(Paths::defaultLocale, settings, true)) {
        return false;
    }

    QStringList protectedLocales = configuredLocales(settings) + arguments;
    protectedLocales.removeDuplicates();
    QStringList activeEntries;
    QSet<QString> activeNames;
    QStringList missingLocales;
    for (const QString &locale : std::as_const(protectedLocales)) {
        bool found = false;
        for (const QString &line : std::as_const(currentEntries)) {
            if (LocaleValidation::localeMatchesGenLine(locale, line)) {
                const QString entry = line.simplified();
                activeEntries.append(entry);
                activeNames.insert(entry.section(' ', 0, 0));
                found = true;
            }
        }
        if (!found) {
            missingLocales.append(locale);
        }
    }
    activeEntries.removeDuplicates();

    for (QString &line : defaults) {
        const QString trimmed = line.trimmed();
        const QString entry = (trimmed.startsWith('#') ? trimmed.mid(1) : trimmed).simplified();
        if (activeNames.contains(entry.section(' ', 0, 0))) {
            // Keep the active encoding for this output name.
            line = activeEntries.contains(entry) ? entry : "# " + entry;
        } else if (std::any_of(missingLocales.cbegin(), missingLocales.cend(), [&entry](const QString &locale) {
                       return LocaleValidation::localeMatchesGenLine(locale, entry);
                   })) {
            line = entry;
        }
    }
    for (const QString &entry : std::as_const(activeEntries)) {
        if (!defaults.contains(entry)) {
            defaults.append(entry);
        }
    }
    return writeLinesAtomic(Paths::localeGen, defaults);
}

bool noop(const QStringList &arguments)
{
    if (!arguments.isEmpty()) {
        return fail(QObject::tr("noop does not accept arguments"));
    }
    return true;
}
} // namespace

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);
    const QStringList arguments = app.arguments().mid(1);

    if (getuid() != 0) {
        fail(QObject::tr("This helper must run as root"));
        return EXIT_FAILURE;
    }
    if (arguments.isEmpty()) {
        fail(QObject::tr("Missing command"));
        return EXIT_FAILURE;
    }

    const QString command = arguments.first();
    const QStringList commandArguments = arguments.mid(1);

    const bool ok = [&]() {
        if (command == "set-locale") {
            return setLocaleValues(commandArguments);
        }
        if (command == "reset-subvariables") {
            return resetSubvariables(commandArguments);
        }
        if (command == "filter-locale-gen") {
            return filterLocaleGen(commandArguments);
        }
        if (command == "enable-locale") {
            return enableLocale(commandArguments);
        }
        if (command == "disable-locale") {
            return disableLocale(commandArguments);
        }
        if (command == "run-locale-gen") {
            return runLocaleGen(commandArguments);
        }
        if (command == "purge-packages") {
            return purgePackages(commandArguments);
        }
        if (command == "reset-locale-gen") {
            return resetLocaleGen(commandArguments);
        }
        if (command == "noop") {
            return noop(commandArguments);
        }
        return fail(QObject::tr("Unknown command: %1").arg(command));
    }();

    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
