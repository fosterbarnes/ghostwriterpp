/*
 * SPDX-FileCopyrightText: 2026 Foster
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef FONTSCALE_H
#define FONTSCALE_H

#include <QFont>
#include <QFontMetrics>
#include <QLatin1Char>
#include <QStringLiteral>

namespace ghostwriterpp
{
/**
 * Settings store font sizes in 96-DPI points (Windows/Linux Qt semantics).
 * Qt on macOS maps 1pt to 1 logical px (72 DPI), so scale up there so the
 * same setting looks the same on every platform.
 */
inline qreal displayPointSize(qreal settingPointSize)
{
#ifdef Q_OS_MACOS
    return settingPointSize * 96.0 / 72.0;
#else
    return settingPointSize;
#endif
}

/**
 * Width of one "paper" character, used to size the editor and preview
 * text columns. A fixed font keeps the width independent of user fonts.
 */
inline int paperCharWidth()
{
    QFont f;
    f.setStyleHint(QFont::Monospace);
    f.setFamily(QStringLiteral("Courier New"));
    f.setPointSizeF(displayPointSize(12));
    return QFontMetrics(f).horizontalAdvance(QLatin1Char('@'));
}
} // namespace ghostwriterpp

#endif // FONTSCALE_H
