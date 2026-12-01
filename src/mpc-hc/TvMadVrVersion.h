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

// Which madVR is installed: its version and, as far as it can be told, its build.
// madVR reports only its version number (IMadVRInfo "version", the same as its file version), and its
// test builds carry the version of the release they're based on: 0.92.17 test build 210 says 0.92.17.0
// just like the 0.92.17 release. So the build is recognised from the file itself:
//   - a list of known builds (SHA-256 of madVR64.ax / madVR.ax)
//   - otherwise its date: a test build is much newer than the release of the same version
// TvMode "MadVrBuild" overrides it (0 auto, 1 release, 2 test build) in case the detection is wrong.
struct TvMadVrBuild {
    bool found = false;     // a madVR file was found
    CStringW path;          // madVR64.ax / madVR.ax in use or registered
    CStringW version;       // "0.92.17.0"
    CStringW date;          // the file's date, "2026-02-11"
    bool known = false;     // in the list of known builds
    bool testBuild = false; // a test (beta) build
    CStringW name;          // "0.92.17 test build 210", "0.92.17", "0.92.17 test build (2026-02-11)"
    CStringW note;          // "until Feb 2027" (a test build that stops working then)
};

class CTvMadVrVersion
{
public:
    static const TvMadVrBuild& Detect();  // read once per file (cached; hashing takes a moment)
    static int Choice();                  // the MadVrBuild setting: 0 auto, 1 release, 2 test build
    static bool IsTestBuild();            // after the setting
    static CStringW Summary();            // for the Info panel: "0.92.17 test build 210 (until Feb 2027)"
    static CStringW ChoiceText(int v);    // the setting's value text: "Auto: 0.92.17 test build 210", ...
};
