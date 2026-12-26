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

interface IFilterGraph;

// The player's own subtitle style (Subtitle options) for XySubFilter. The filter reads its default style from its settings when it
// is loaded (HKCU\Software\Gabest\XySubFilter\Text, "style2"), in the form the player uses for its own; so the style is written there
// just before that. It is for text subtitles without a style of their own, as in the internal renderer.
// Switched off, the style that was there before is put back.
class CTvXyStyle
{
public:
    static void Switch(bool on);                  // TvOpt::XyOwnStyle has changed
    static void BeforeLoad(IFilterGraph* pGraph); // the graph is about to try XySubFilter (any thread)
    static bool NeedsReopen();                    // the style has changed since XySubFilter was loaded
};
