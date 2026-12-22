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

#include <d3d9.h>
#include <mvrInterfaces.h>
#include <vector>

// madVR's profile groups (madVR's window: "create profile group"): settings pages with several sets of values, one of them in
// use. A group sits in one folder of madVR's settings ("processing", "scalingParent", "rendering", "devices\<id>") and holds one
// or more of its pages; its rules, a key or the user pick the profile.
class CTvMadVrProfiles
{
public:
    struct Profile {
        CStringW name;
        bool active = false;
        CStringW key;                // the shortcut that activates it ("Ctrl+F9")
        CStringW onActivate, onDeactivate; // command lines madVR runs then
    };
    struct Group {
        CStringW at;                 // the folder it is in
        CStringW name;
        std::vector<CStringW> pages; // madVR's names of its pages ("lumaUp")
        std::vector<Profile> profiles;
        bool automatic = false;      // madVR picks the profile (by the rules)
        CStringW rules;
        CStringW key;                // the shortcut that goes through its profiles
        CStringW Path() const { return at + L"\\" + name; }
        const Profile* Active() const;
        bool Has(LPCWSTR page) const;
    };

    static std::vector<Group> Groups(IUnknown* madVr, const CStringW& at);
    static bool Find(IUnknown* madVr, const CStringW& at, const CStringW& name, Group& group);
    // The new group's pages must not be in a group yet, and all be in the folder `at`; its first profile has the pages' values
    static bool Create(IUnknown* madVr, const CStringW& at, const std::vector<CStringW>& pages, const CStringW& name, const CStringW& first);
    static bool Copy(IUnknown* madVr, const Group& group, const CStringW& from, const CStringW& name); // a new profile, with the values of another
    static bool Use(IUnknown* madVr, const Group& group, const CStringW& profile);
    static bool Automatic(IUnknown* madVr, const Group& group);
    static bool Delete(IUnknown* madVr, const Group& group, const CStringW& profile); // not the last one
    // Removes the group with all its profiles: the pages keep the values of `keep`
    static bool DeleteGroup(IUnknown* madVr, const Group& group, const CStringW& keep);
    // Another name for a profile, or for the group itself (profile empty). The rules of the group follow
    static bool Rename(IUnknown* madVr, const Group& group, const CStringW& profile, const CStringW& name);
    // "keyActivateProfile", "activateCmdline", "deactivateCmdline" of a profile; "keyToggleProfiles" of the group (profile empty)
    static bool SetText(IUnknown* madVr, const Group& group, const CStringW& profile, LPCWSTR id, const CStringW& value);
};