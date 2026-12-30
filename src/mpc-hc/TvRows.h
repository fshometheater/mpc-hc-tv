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

// Rows y0 .. y1 of a picture, on up to four threads when it is a big one. Windows' own thread pool: its threads sleep
// between two frames, where concurrency::parallel_for keeps one per core spinning for a while after each, which
// cost more than the drawing itself while the control bar moved. Keep this file ASCII-only (see TvMenu.cpp).
template<class Row>
void TvForRows(int y0, int y1, size_t pixels, const Row& row)
{
    constexpr int kBands = 4;
    struct Job {
        const Row* row;
        int y0, rows;
        volatile LONG next;
        void Run() // takes band after band until none is left
        {
            for (LONG i = InterlockedIncrement(&next) - 1; i < kBands; i = InterlockedIncrement(&next) - 1) {
                const int end = y0 + MulDiv(rows, i + 1, kBands);
                for (int y = y0 + MulDiv(rows, i, kBands); y < end; y++) {
                    (*row)(y);
                }
            }
        }
    } job = { &row, y0, std::max(0, y1 - y0), 0 };

    PTP_WORK work = nullptr;
    if (pixels > 2000000 && job.rows >= kBands) { // a whole panel at 4K; sharing out the bar costs more than it saves
        work = CreateThreadpoolWork([](PTP_CALLBACK_INSTANCE, PVOID p, PTP_WORK) { static_cast<Job*>(p)->Run(); }, &job, nullptr);
        for (int i = 1; work && i < kBands; i++) {
            SubmitThreadpoolWork(work);
        }
    }
    job.Run();
    if (work) {
        WaitForThreadpoolWorkCallbacks(work, TRUE); // those that never started have nothing left to do
        CloseThreadpoolWork(work);
    }
}
