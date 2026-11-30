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

class CMainFrame;

// Laser-dimming guard (test stage): works on the finished picture the video renderer hands to Windows
// (DXGI Present of the player's own window, any renderer presenting through DXGI 1.2 / Direct3D 11, e.g.
// madVR's D3D11 presentation or MPC Video Renderer), so it sees exactly what the projector receives.
//   - measures every frame on the GPU (average brightness and the brightest 0.05 %)
//   - holds the picture back by a fixed time (look-ahead), the audio delayed to match
//   - models the projector's dynamic laser (DBLE High / Low) and rolls off the highlights the dimmed
//     laser can't show yet, until it has caught up
// Off unless TV options > Laser dimming (test) is on (TvMode "LaserGuard" = 1); the readings go to
// %TEMP%\mpc-hc-tv-laser.log. "LaserLookAheadMs" (0..400, default 100) sets the delay, "LaserMode"
// (0 measure only, 1 DBLE High (default), 2 DBLE Low) what it guards for.
class CTvLaserGuard
{
public:
    static bool Enabled();                          // the test setting
    static void OnMediaLoaded(CMainFrame* pMainFrame); // installs the hook (once) and delays the audio to match
    static void OnCloseMedia();                     // stops (the graph and its renderer go away)
    static void Flush();                            // after a seek: drop the held frames
    static void Refresh(CMainFrame* pMainFrame);    // a setting changed (TV options > Laser dimming): apply it now
};
