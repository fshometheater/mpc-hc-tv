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

#include <array>
#include <deque>
#include <memory>
#include <mutex>
#include <vector>

// Small pictures of the film at any place, for the seek preview. The file is opened a second time (LAV Splitter
// and LAV Video, without a renderer) on a thread of its own, only once pictures are asked for, and
// closed again when none have been for a while. Each picture is the key frame at or before the asked place; once that
// rests and the film would go somewhere else from there, the frame at that place follows (decoded up from the key frame).
// They look as the film does on the screen: with madVR, its own frame before and after its processing says what it
// does to the brightness (tone mapping), and the colors go into the gamut it sends to the display. Without it HDR is
// brought down to SDR in a fixed way.
class CTvThumbs
{
public:
    struct Picture {
        int w = 0, h = 0;
        std::vector<DWORD> px;   // B G R X, top-down
        REFERENCE_TIME at = 0;   // where it is in the film
        bool exact = false;      // made for one place, not a key frame: from and to are that place
        REFERENCE_TIME from = 0; // the key frame's time
        REFERENCE_TIME to = 0;   // the latest place this key frame was found for
        bool pq = false;         // coded for madVR's HDR output (PQ, BT.2020)
    };
    // How the film gets to the screen
    struct Display {
        CComPtr<IUnknown> madVr;  // null: another renderer
        CStringW gamut;           // of what madVR sends in SDR ("BT.2020" ...), empty = not known
        bool pq = false;          // madVR sends HDR to the display: its overlay bitmaps go into that signal as they are
    };
    // How much it may cost
    struct Effort {
        int smooth = 1;   // pictures while the place keeps moving: 0 few, 1 normal, 2 as many as there is time for
        bool gpu = false; // the graphics card decodes. Takes several hundred MB of its memory, so the file is closed again soon
    };
    // What madVR makes of each brightness: the brightest channel (0..1, linear light, 1 = the display's white) for each
    // value of it before (8 bits, as coded), -1 = not seen yet
    using Look = std::array<float, 256>;

    static CTvThumbs& Instance();

    static bool CanShow(const CStringW& path); // not for discs in a drive, live streams and transcoded ones

    // The picture wanted next (the last one asked for counts). place: where the film would go from there, -1 = the key frame
    // is enough. width: of the picture as it is shown
    void Want(const CStringW& path, REFERENCE_TIME rt, REFERENCE_TIME place, int width, int rotation, const Display& display, const Effort& effort);
    // The picture for this place, or shown (what is on the screen now, null: the last one made) while that is on its way. Null: none yet
    std::shared_ptr<const Picture> Get(REFERENCE_TIME rt, REFERENCE_TIME place, const Picture* shown);
    void Close(DWORD waitMs);    // lets go of the file

private:
    CTvThumbs() = default;
    ~CTvThumbs() = delete; // lives as long as the process, as its thread does

    static UINT __stdcall ThreadProc(void* self);
    void Run();
    const Picture* Find(REFERENCE_TIME rt) const; // its key frame; m_lock held
    const Picture* FindExact(REFERENCE_TIME place) const; // the very place; m_lock held

    std::mutex m_lock;
    HANDLE m_hThread = nullptr;
    HANDLE m_hWake = nullptr;    // something new to do
    HANDLE m_hAbort = nullptr;   // the file isn't wanted any more
    HANDLE m_hClosed = nullptr;  // no file open
    CStringW m_path;             // empty: none wanted
    REFERENCE_TIME m_rtWant = -1;
    REFERENCE_TIME m_rtPlace = -1;
    int m_nWidth = 0;
    int m_nRotation = 0;
    Display m_display;
    Effort m_effort;
    CStringW m_failed;           // couldn't be opened: not tried again
    std::deque<std::shared_ptr<Picture>> m_cache; // newest first
};
