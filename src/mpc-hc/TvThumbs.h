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

#include <deque>
#include <memory>
#include <mutex>
#include <vector>

// Small pictures of the film at any place, for the seek preview. The file is opened a second time (LAV Splitter
// and LAV Video, in software, without a renderer) on a thread of its own, only once pictures are asked for, and
// closed again when none have been for a while. Each picture is the key frame at or before the asked place.
// HDR pictures are brought down to SDR.
class CTvThumbs
{
public:
    struct Picture {
        int w = 0, h = 0;
        std::vector<DWORD> px;   // B G R X, top-down
        REFERENCE_TIME from = 0; // the key frame's time
        REFERENCE_TIME to = 0;   // the latest place this key frame was found for
    };

    static CTvThumbs& Instance();

    static bool CanShow(const CStringW& path); // not for discs in a drive, live streams and transcoded ones

    // The picture wanted next (the last one asked for counts). width: of the picture as it is shown
    void Want(const CStringW& path, REFERENCE_TIME rt, int width, int rotation);
    // The picture for this place, or the last one made while that is on its way. Null: none yet
    std::shared_ptr<const Picture> Get(REFERENCE_TIME rt);
    void Close(DWORD waitMs);    // lets go of the file

private:
    CTvThumbs() = default;
    ~CTvThumbs() = delete; // lives as long as the process, as its thread does

    static UINT __stdcall ThreadProc(void* self);
    void Run();
    const Picture* Find(REFERENCE_TIME rt) const; // m_lock held

    std::mutex m_lock;
    HANDLE m_hThread = nullptr;
    HANDLE m_hWake = nullptr;    // something new to do
    HANDLE m_hAbort = nullptr;   // the file isn't wanted any more
    HANDLE m_hClosed = nullptr;  // no file open
    CStringW m_path;             // empty: none wanted
    REFERENCE_TIME m_rtWant = -1;
    int m_nWidth = 0;
    int m_nRotation = 0;
    CStringW m_failed;           // couldn't be opened: not tried again
    std::deque<std::shared_ptr<Picture>> m_cache; // newest first
};
