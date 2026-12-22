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

#include "stdafx.h"
#include "TvMadVrProfiles.h"
#include <algorithm>

namespace
{
    CStringW GetText(IMadVRSettings2* s, const CStringW& path)
    {
        std::vector<wchar_t> text(32768);
        int n = static_cast<int>(text.size());
        return s->SettingsGetString(path, text.data(), &n) ? CStringW(text.data()) : CStringW();
    }

    // the short name madVR keeps a folder under: "Profile2{lumaUp}" for the profile shown as "HD"
    CStringW FolderId(IMadVRSettings2* s, const CStringW& at, const CStringW& name, LPCWSTR wanted)
    {
        for (int i = 0;; i++) {
            wchar_t id[512], shown[256], type[64];
            int a = _countof(id), b = _countof(shown), c = _countof(type);
            if (!s->SettingsEnumFolders(at, i, id, shown, type, &a, &b, &c)) {
                return L"";
            }
            if (_wcsicmp(type, wanted) == 0 && name == shown) {
                return id;
            }
        }
    }

    UINT32 Number(const std::vector<BYTE>& d, size_t at)
    {
        UINT32 v = 0;
        if (at + sizeof(v) <= d.size()) {
            memcpy(&v, &d[at], sizeof(v));
        }
        return v;
    }

    // madVR's exported settings are folders in folders, each: its size (4 bytes, without these 4), then texts with their length
    // in bytes in front: type, id (both 8 bit), name (16 bit) ... Changes the name of the folder at `ids` (its id and those of
    // the folders around it, outermost first), and the sizes around it.
    bool RenameInExport(std::vector<BYTE>& d, const std::vector<CStringA>& ids, const CStringW& from, const CStringW& to)
    {
        if (d.size() < 16 || memcmp(d.data(), "mcfg", 4) != 0 || ids.empty()) {
            return false;
        }
        size_t begin = 16, end = d.size(), nameAt = 0;
        std::vector<size_t> sizes; // where the sizes of the folders around the name are
        for (const CStringA& id : ids) {
            bool found = false;
            for (size_t i = begin; i + 12 < end; i++) {
                const size_t size = Number(d, i), type = i + 4, typeLen = Number(d, type);
                if (size < 12 || size > end - type || typeLen < 2 || typeLen > 16 || type + 4 + typeLen + 4 > end) {
                    continue;
                }
                const size_t idAt = type + 4 + typeLen, idLen = Number(d, idAt);
                if (idLen != static_cast<size_t>(id.GetLength()) || idAt + 4 + idLen > type + size || memcmp(&d[idAt + 4], id.GetString(), idLen) != 0 ||
                        !std::all_of(d.begin() + type + 4, d.begin() + idAt, [](BYTE c) { return isalpha(c) != 0; })) {
                    continue;
                }
                sizes.push_back(i);
                nameAt = idAt + 4 + idLen;
                begin = nameAt;
                end = type + size;
                found = true;
                break;
            }
            if (!found) {
                return false;
            }
        }
        const UINT32 was = from.GetLength() * sizeof(wchar_t), now = to.GetLength() * sizeof(wchar_t);
        if (Number(d, nameAt) != was || nameAt + 4 + was > end || memcmp(&d[nameAt + 4], from.GetString(), was) != 0) {
            return false;
        }
        for (size_t at : sizes) {
            const UINT32 size = Number(d, at) + now - was;
            memcpy(&d[at], &size, sizeof(size));
        }
        memcpy(&d[nameAt], &now, sizeof(now));
        d.erase(d.begin() + nameAt + 4, d.begin() + nameAt + 4 + was);
        const BYTE* text = reinterpret_cast<const BYTE*>(to.GetString());
        d.insert(d.begin() + nameAt + 4, text, text + now);
        return true;
    }
}

const CTvMadVrProfiles::Profile* CTvMadVrProfiles::Group::Active() const
{
    for (const Profile& p : profiles) {
        if (p.active) {
            return &p;
        }
    }
    return nullptr;
}

bool CTvMadVrProfiles::Group::Has(LPCWSTR page) const
{
    return std::any_of(pages.begin(), pages.end(), [page](const CStringW& p) { return p.CompareNoCase(page) == 0; });
}

std::vector<CTvMadVrProfiles::Group> CTvMadVrProfiles::Groups(IUnknown* madVr, const CStringW& at)
{
    std::vector<Group> out;
    CComQIPtr<IMadVRSettings2> s(madVr);
    if (!s || at.IsEmpty()) {
        return out;
    }
    for (int i = 0;; i++) {
        wchar_t id[512], name[256], type[64];
        int a = _countof(id), b = _countof(name), c = _countof(type);
        if (!s->SettingsEnumFolders(at, i, id, name, type, &a, &b, &c)) {
            break;
        }
        const CStringW folder(id); // "ProfileRoot{lumaUp+lumaDown}"
        const int open = folder.Find(L'{'), close = folder.ReverseFind(L'}');
        if (_wcsicmp(type, L"profileRoot") != 0 || open < 0 || close < open) {
            continue;
        }
        Group g;
        g.at = at;
        g.name = name;
        const CStringW pages = folder.Mid(open + 1, close - open - 1);
        int pos = 0;
        for (CStringW p = pages.Tokenize(L"+", pos); pos >= 0; p = pages.Tokenize(L"+", pos)) {
            g.pages.push_back(p);
        }
        for (int k = 0;; k++) {
            wchar_t profile[256];
            int n = _countof(profile);
            if (!s->SettingsEnumProfiles(g.Path(), k, profile, &n)) {
                break;
            }
            const CStringW path = g.Path() + L"\\" + profile + L"\\";
            g.profiles.push_back({ profile, !!s->SettingsIsProfileActive(g.Path(), profile), GetText(s, path + L"keyActivateProfile"),
                                   GetText(s, path + L"activateCmdline"), GetText(s, path + L"deactivateCmdline") });
        }
        g.automatic = !!s->SettingsIsProfileAutoselected(g.Path());
        g.rules = GetText(s, g.Path() + L"\\autoselectRules").Trim();
        g.key = GetText(s, g.Path() + L"\\keyToggleProfiles");
        out.push_back(g);
    }
    return out;
}

bool CTvMadVrProfiles::Find(IUnknown* madVr, const CStringW& at, const CStringW& name, Group& group)
{
    for (const Group& g : Groups(madVr, at)) {
        if (g.name == name) {
            group = g;
            return true;
        }
    }
    return false;
}

bool CTvMadVrProfiles::Create(IUnknown* madVr, const CStringW& at, const std::vector<CStringW>& pages, const CStringW& name, const CStringW& first)
{
    CComQIPtr<IMadVRSettings2> s(madVr);
    CStringW list;
    for (const CStringW& p : pages) {
        list += (list.IsEmpty() ? L"" : L"|") + p;
    }
    return s && !list.IsEmpty() && s->SettingsCreateProfileGroup(at, list, name, first);
}

bool CTvMadVrProfiles::Copy(IUnknown* madVr, const Group& group, const CStringW& from, const CStringW& name)
{
    CComQIPtr<IMadVRSettings2> s(madVr);
    return s && s->SettingsDuplicateProfile(group.Path(), from, name);
}

bool CTvMadVrProfiles::Use(IUnknown* madVr, const Group& group, const CStringW& profile)
{
    CComQIPtr<IMadVRSettings2> s(madVr);
    return s && s->SettingsActivateProfile(group.Path(), profile);
}

bool CTvMadVrProfiles::Automatic(IUnknown* madVr, const Group& group)
{
    CComQIPtr<IMadVRSettings2> s(madVr);
    return s && s->SettingsAutoselectProfile(group.Path());
}

bool CTvMadVrProfiles::Delete(IUnknown* madVr, const Group& group, const CStringW& profile)
{
    CComQIPtr<IMadVRSettings2> s(madVr);
    return s && group.profiles.size() > 1 && s->SettingsDeleteProfile(group.Path(), profile);
}

bool CTvMadVrProfiles::DeleteGroup(IUnknown* madVr, const Group& group, const CStringW& keep)
{
    CComQIPtr<IMadVRSettings2> s(madVr);
    if (!s || std::none_of(group.profiles.begin(), group.profiles.end(), [&](const Profile& p) { return p.name == keep; })) {
        return false;
    }
    for (const Profile& p : group.profiles) { // madVR only removes a group with one profile left
        if (p.name != keep && !s->SettingsDeleteProfile(group.Path(), p.name)) {
            return false;
        }
    }
    return !!s->SettingsDeleteProfileGroup(group.Path());
}

bool CTvMadVrProfiles::SetText(IUnknown* madVr, const Group& group, const CStringW& profile, LPCWSTR id, const CStringW& value)
{
    CComQIPtr<IMadVRSettings2> s(madVr);
    return s && s->SettingsSetString(group.Path() + (profile.IsEmpty() ? CStringW() : L"\\" + profile) + L"\\" + id, value);
}

// madVR has no call for this: its settings are exported, the name is changed in there, and they are imported again. A copy
// under the new name would lose the shortcut, the command lines and the place in the list.
bool CTvMadVrProfiles::Rename(IUnknown* madVr, const Group& group, const CStringW& profile, const CStringW& name)
{
    CComQIPtr<IMadVRSettings2> s(madVr);
    const CStringW from = profile.IsEmpty() ? group.name : profile;
    if (!s || name.IsEmpty() || name.FindOneOf(L"\\\"{}|\r\n") >= 0) {
        return false; // these would break madVR's paths or its rules
    }
    if (name == from) {
        return true;
    }
    std::vector<CStringA> ids;
    int pos = 0;
    for (CStringW part = group.at.Tokenize(L"\\", pos); pos >= 0; part = group.at.Tokenize(L"\\", pos)) {
        ids.push_back(CStringA(part));
    }
    const CStringW root = FolderId(s, group.at, group.name, L"profileRoot");
    ids.push_back(CStringA(root));
    if (!profile.IsEmpty()) {
        ids.push_back(CStringA(FolderId(s, group.at + L"\\" + root, profile, L"profile")));
    }
    if (std::any_of(ids.begin(), ids.end(), [](const CStringA& id) { return id.IsEmpty(); })) {
        return false;
    }
    LPVOID buf = nullptr;
    int size = 0;
    if (!s->SettingsExport(&buf, &size) || !buf) {
        return false;
    }
    std::vector<BYTE> before(static_cast<BYTE*>(buf), static_cast<BYTE*>(buf) + size);
    LocalFree(buf);
    std::vector<BYTE> after = before;
    if (!RenameInExport(after, ids, from, name) || !s->SettingsImport(after.data(), static_cast<int>(after.size()))) {
        return false;
    }
    // read back: the same group with only that name changed, else everything as it was
    Group now;
    bool ok = Find(madVr, group.at, profile.IsEmpty() ? name : group.name, now) && now.profiles.size() == group.profiles.size() &&
              now.pages == group.pages && now.rules == group.rules && now.key == group.key;
    for (size_t i = 0; ok && i < now.profiles.size(); i++) {
        const Profile& a = group.profiles[i], & b = now.profiles[i];
        ok = b.name == (a.name == profile ? name : a.name) && a.key == b.key && a.onActivate == b.onActivate && a.onDeactivate == b.onDeactivate;
    }
    if (!ok) {
        s->SettingsImport(before.data(), static_cast<int>(before.size()));
        return false;
    }
    if (!profile.IsEmpty() && !now.rules.IsEmpty()) { // the rules name their profiles in quotes
        CStringW rules = GetText(s, now.Path() + L"\\autoselectRules");
        if (rules.Replace(L'"' + profile + L'"', L'"' + name + L'"') > 0) {
            s->SettingsSetString(now.Path() + L"\\autoselectRules", rules);
        }
    }
    return true;
}