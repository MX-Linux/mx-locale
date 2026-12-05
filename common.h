/**********************************************************************
 *
 **********************************************************************
 * Copyright (C) 2023-2026 MX Authors
 *
 * Authors: Adrian <adrian@mxlinux.org>
 *          MX Linux <http://mxlinux.org>
 *
 * This is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this package. If not, see <http://www.gnu.org/licenses/>.
 **********************************************************************/
#pragma once

#include <algorithm>

#include <QFileInfo>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QString>
#include <QStringList>

namespace ExecutableResolution
{
inline QString resolveExecutable(const QString &program)
{
    if (QFileInfo(program).isAbsolute()) {
        return program;
    }

    const QString resolved = QStandardPaths::findExecutable(program, {"/usr/sbin", "/usr/bin", "/sbin", "/bin"});
    return resolved.isEmpty() ? program : resolved;
}
} // namespace ExecutableResolution

namespace LocaleValidation
{
inline const QStringList localeCategories {"LC_CTYPE", "LC_NUMERIC", "LC_TIME", "LC_COLLATE", "LC_MONETARY", "LC_MESSAGES",
                                    "LC_PAPER", "LC_NAME", "LC_ADDRESS", "LC_TELEPHONE", "LC_MEASUREMENT",
                                    "LC_IDENTIFICATION"};

inline bool isSafeLocaleToken(const QString &value)
{
    static const QRegularExpression regex(R"(^[A-Za-z0-9_.@-]+$)");
    return regex.match(value).hasMatch();
}

inline bool parseLocaleAssignment(const QString &line, QString &key, QString &value)
{
    static const QRegularExpression regex(
        R"re(^\s*(?:export\s+)?([A-Z_]+)\s*=\s*(?:"([^"]*)"|'([^']*)'|([^#\s]+))\s*(?:#.*)?$)re");
    const auto match = regex.match(line);
    if (!match.hasMatch()) {
        return false;
    }
    key = match.captured(1);
    value = match.captured(2);
    if (value.isEmpty()) {
        value = match.captured(3);
    }
    if (value.isEmpty()) {
        value = match.captured(4);
    }
    return isSafeLocaleToken(value);
}

inline bool isSafeLocaleGenLine(const QString &value)
{
    static const QRegularExpression regex(R"(^[A-Za-z0-9_.@-]+(?:\s+[A-Za-z0-9_.@-]+)?$)");
    return regex.match(value).hasMatch();
}

inline QString normalizedCharset(QString charset)
{
    return charset.toLower().remove('-').remove('_');
}

inline QString canonicalLocaleName(QString value, const QString &defaultCharset = {})
{
    const qsizetype modifierIndex = value.indexOf('@');
    const QString modifier = modifierIndex < 0 ? QString {} : value.mid(modifierIndex);
    if (modifierIndex >= 0) {
        value.truncate(modifierIndex);
    }
    const qsizetype charsetIndex = value.indexOf('.');
    QString charset = charsetIndex < 0 ? defaultCharset : value.mid(charsetIndex + 1);
    if (charsetIndex >= 0) {
        value.truncate(charsetIndex);
    }
    charset = normalizedCharset(charset);
    return value + (charset.isEmpty() ? QString {} : '.' + charset) + modifier;
}

inline QString localeGenKey(const QString &line)
{
    const QStringList fields = line.simplified().split(' ');
    if (fields.size() != 2) {
        return line.simplified();
    }
    const QString &charset = fields.at(1);
    return canonicalLocaleName(fields.first(), charset) + ' ' + normalizedCharset(charset);
}

inline bool localeMatchesGenLine(const QString &locale, const QString &line)
{
    const QStringList fields = line.simplified().split(' ', Qt::SkipEmptyParts);
    if (fields.isEmpty()) {
        return false;
    }
    const QString name = canonicalLocaleName(locale);
    return name == canonicalLocaleName(fields.first())
        || name == canonicalLocaleName(fields.first(), fields.value(1));
}

inline bool localeMatchesGenLines(const QString &locale, const QStringList &entries)
{
    return std::any_of(entries.cbegin(), entries.cend(), [&locale](const QString &entry) {
        return localeMatchesGenLine(locale, entry);
    });
}
} // namespace LocaleValidation

namespace ManualPackages
{
inline bool isManualPackageName(const QString &value)
{
    static const QRegularExpression regex(R"(\Amx-(?:docs|faq)-[a-z]{2,3}(?:-[a-z]{2,4})?\z)");
    return regex.match(value).hasMatch();
}
} // namespace ManualPackages

// System paths
namespace Paths
{
// Locale configuration files
inline const QString localeGen {"/etc/locale.gen"};
#ifdef MX_LOCALE_ARCH
inline const QString defaultLocale {"/etc/locale.conf"};
#else
inline const QString defaultLocale {"/etc/default/locale"};
#endif

// Application data directories
inline const QString mxLocaleLib {"/usr/lib/mx-locale"};
inline const QString mxLocaleDoc {"/usr/share/doc/mx-locale"};

// System locale directories
inline const QString i18nSupported {"/usr/share/i18n/SUPPORTED"};
inline const QString i18nSupportedLocal {"/usr/local/share/i18n/SUPPORTED"};
inline const QString i18nLocales {"/usr/share/i18n/locales"};
inline const QString i18nLocalesLocal {"/usr/local/share/i18n/locales"};

// Standard system directories
inline const QString usrLib {"/usr/lib"};
inline const QString usrShare {"/usr/share"};
inline const QString usrShareDoc {"/usr/share/doc"};
} // namespace Paths
