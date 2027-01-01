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

interface IMpcAudioRendererFilter;

// The audio output page: which audio renderer is used and the settings of MPC Audio Renderer. It changes the one that plays the film, or,
// when none does, one of its own, and saves them as the renderer's own settings window does.
class CTvAudioOut
{
public:
    // The renderer to ask and change; never null unless it can't be made
    static CComPtr<IMpcAudioRendererFilter> Target(IFilterGraph* graph);
    static void Forget(); // the one of its own

    // The audio renderer setting (used from the next file on): by place in Renderers()
    static std::vector<CStringW> Renderers();
    static int Renderer();
    static void SetRenderer(int index);
    static bool IsMpc(); // MPC Audio Renderer is set
    static CStringW Name(const CStringW& displayName);

    // Everything set so that the film's channels and bitstreams leave the player as they are
    static bool IsAsFilm(IMpcAudioRendererFilter* p, IBaseFilter* lavAudio);
    static void SetAsFilm(IMpcAudioRendererFilter* p, IBaseFilter* lavAudio, bool on);

    static std::vector<CStringW> Devices(); // the first: Windows' default
    static int Device(IMpcAudioRendererFilter* p);
    static void SetDevice(IMpcAudioRendererFilter* p, int index);

    // What is played now; empty: nothing, or not by MPC Audio Renderer
    struct Now {
        CStringW film, sent, windows;
        bool operator==(const Now& o) const { return film == o.film && sent == o.sent && windows == o.windows; }
    };
    static Now Playing(IFilterGraph* graph);

    static CStringW Summary(IFilterGraph* graph, IBaseFilter* lavAudio);

private:
    static CComPtr<IMpcAudioRendererFilter> InGraph(IFilterGraph* graph);
    static CComPtr<IMpcAudioRendererFilter> s_own;
    static std::vector<std::pair<CStringW, CStringW>> s_devices; // name, id
    static CStringW s_other; // a renderer picked in the Options: it stays in the list after another was chosen
};
