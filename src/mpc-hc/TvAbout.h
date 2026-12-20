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

#include <vector>

class CMainFrame;

// What Settings > About shows: versions of this build and of what it plays with, and the PC it runs on.
struct TvAboutLine {
    CStringW text;
    CStringW value;        // empty: a heading
    bool own = false;      // the value is one of TV Mode's own texts (translated), not a name or number
};

class CTvAbout
{
public:
    static void Build(CMainFrame* pMainFrame, const CStringW& renderer, std::vector<TvAboutLine>& lines);
};
