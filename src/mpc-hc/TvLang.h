/*
 * TV mode for MPC-HC (personal fork).
 *
 * This file is part of MPC-HC.
 *
 * MPC-HC is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 3 of the License, or
 * (at your option) any later version.
 *
 * MPC-HC is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 *
 */

#pragma once

// TV Mode's text in the player's interface language. Translations come from
// Lang\mpc-hc-tv.<language>.po next to the player's own Lang\mpcresources.<language>.dll
// (keyed by the English text), then from MPC-HC's own string table for the words it already
// has ("Audio", "Subtitles", "Chapters"...). Anything without a translation, and every text
// while the interface is English, comes back unchanged. All-capital texts ("PAUSED",
// "FRAME RATE") come back in capitals. The result stays valid for the life of the program.
// Safe to call from any thread.
LPCWSTR TvText(LPCWSTR english);

// The same for a format string ("Chapter %d"): a translation is used only if its % conversions
// are exactly the English ones, in the same order, so it can't break the Format call.
LPCWSTR TvFmt(LPCWSTR englishFormat);
