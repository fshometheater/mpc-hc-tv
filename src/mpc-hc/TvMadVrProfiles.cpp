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
            g.profiles.push_back({ profile, !!s->SettingsIsProfileActive(g.Path(), profile) });
        }
        g.automatic = !!s->SettingsIsProfileAutoselected(g.Path());
        std::vector<wchar_t> rules(32768);
        int n = static_cast<int>(rules.size());
        if (s->SettingsGetString(g.Path() + L"\\autoselectRules", rules.data(), &n)) {
            g.rules = rules.data();
            g.rules.Trim();
        }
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