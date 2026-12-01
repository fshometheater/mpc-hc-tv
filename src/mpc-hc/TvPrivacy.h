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

class CPlaylistItem;

// Keeps secrets in web addresses out of everything the player stores or shows. Media servers hand
// players stream addresses with an access key in them (Jellyfin / Emby "api_key" / "ApiKey", Plex
// "X-Plex-Token", ...), which open the whole account, not just the one file; an address can also carry
// a user name and password ("http://user:pass@host/..."). The player still opens the address as it is;
// only what it remembers (history, recent files, Windows' recent items, the saved playlist), shows
// (window title) and serves (web interface) leaves the secret out.
class CTvPrivacy
{
public:
    // A web address with an access key, token or password in it
    static bool HasSecret(LPCWSTR text);
    // The same text with the secret values replaced by "hidden" (anything else unchanged)
    static CStringW Redact(LPCWSTR text);
    // A path on another computer: \\server\share, \\?\UNC\..., //server, file://server/..., or a drive
    // letter mapped to a network share
    static bool IsNetworkPath(LPCWSTR text);
    // A file name or address safe inside quotes on a cmd.exe command line: a web address gets its quote
    // characters encoded (%22), control characters are dropped; empty when it can't be made safe
    static CStringW ForQuotedCommandLine(LPCWSTR text);
    // A playlist entry whose file, subtitles, label or source address has a secret in it
    static bool PlaylistItemHasSecret(const CPlaylistItem& pli);
    // At start: history and recent-file entries kept by older builds that have a secret in them go
    static void PurgeStoredSecrets();
};
