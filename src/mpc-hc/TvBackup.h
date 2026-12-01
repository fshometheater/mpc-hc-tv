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

// Backup and restore of the player's settings, in parts: LAV Audio, LAV Video, LAV Splitter, madVR (with
// the files its settings point to: 3DLUTs, calibration files), TV Mode, keys and remote, MPC-HC (settings
// only), MPC-HC's shader files and MPC-HC's history (recent files, resume positions, window positions).
// One backup file holds any of them (UTF-8 text, "*.mpctv"); a restore picks which of the parts in it to apply.
//   - MPC-HC's own store (registry or portable ini, either way): each part is a set of its sections /
//     values, written back in place of what's there (so a restored part is exactly the backed-up one).
//     Subtitle download logins are left out of a backup, and a restore keeps this PC's.
//   - madVR: its whole settings record (IMadVRSettings::SettingsExport / SettingsImport); madVR saves it
//     itself, so it applies at once. The files it points to go back to their place, or to
//     Documents\MPC-HC TV\madVR files (madVR then pointed there) when that isn't possible.
//   - shader files: back into the player's Shaders folders (files that are there unchanged are left), or
//     to Documents\MPC-HC TV\Shader files when that folder can't be written to (Program Files)
// The player keeps its settings in memory and saves them when it exits, so the MPC-HC store parts are
// staged and applied at the next start, before the settings are read (ApplyPending, from mplayerc.cpp).
// A backup from another PC (told by a hash of Windows' machine id) can keep this PC's audio and display
// devices.
class CTvBackup
{
public:
    enum Part { LavAudio, LavVideo, LavSplitter, MadVr, Tv, Keys, Mpc, ShaderFiles, MpcHistory, PartCount };

    struct Info {
        bool valid = false;
        CStringW path, name;         // the file, and its name without the folder
        CStringW created, player, madVr;
        bool otherPc = false;        // made on another PC
        bool has[PartCount] = {};
    };

    static LPCWSTR PartName(int part);
    static bool PartDefault(int part);          // ticked by default (all but MPC-HC's history)
    static CStringW DefaultFolder();            // Documents\MPC-HC TV\Backups
    static CStringW NewFileName();              // "MPC-HC TV backup 2026-11-30 1504.mpctv"

    static LPCWSTR PartNote(int part);          // what a part covers, one line (shown under it on the page)
    // Whether there's anything of that part to back up now (madVR: installed)
    static bool Available(int part, IUnknown* madVr);
    static bool Export(const CStringW& path, const bool parts[PartCount], IUnknown* madVr, CStringW& message);

    static std::vector<Info> List(const CStringW& folder); // newest first
    static Info ReadInfo(const CStringW& path);

    // madVR and files are restored at once; the rest is staged for the next start (needRestart = true).
    // keepDevices: this PC's audio and display devices stay as they are.
    static bool Import(const CStringW& path, const bool parts[PartCount], bool keepDevices, IUnknown* madVr, bool& needRestart,
                       CStringW& message);
    static bool HasPending();
    static void ApplyPending();                 // at start-up, before the settings are read
};
