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
#include "TvLaserGuard.h"
#include "TvMode.h"
#include "MainFrm.h"
#include "../filters/switcher/AudioSwitcher/AudioSwitcher.h"
#include <d3d11_1.h>
#include <d3dcompiler.h>
#include <dxgi1_6.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>
#include <vector>

// How it gets the finished picture: the renderer runs inside the player's process, and every frame it
// finishes goes to Windows through IDXGISwapChain::Present (or Present1). Those two entries of the
// swap chain's function table (shared by all of the process's DXGI swap chains) are pointed at our own
// functions, found through a throwaway 16 x 16 swap chain. Ours act only on swap chains drawing into
// the player's own window, then call the original. One Present in, one Present out: the renderer's
// frame queue and timing statistics see exactly what they would without us; with a look-ahead the
// picture in the frame is simply the one from that many presents ago.

namespace
{
    using PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
    using Present1Fn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain1*, UINT, UINT, const DXGI_PRESENT_PARAMETERS*);
    PresentFn g_origPresent = nullptr;
    Present1Fn g_origPresent1 = nullptr;
    // HDR output: the Titan model was measured with an SDR gamma signal, so with PQ (or scRGB) going out
    // the guard stands aside, as ClipGuard does. Seen two ways: the renderer setting its swap chain's
    // colour space (IDXGISwapChain3::SetColorSpace1, entry 38), and the display in Windows' HDR mode.
    using SetColorSpace1Fn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain3*, DXGI_COLOR_SPACE_TYPE);
    SetColorSpace1Fn g_origSetColorSpace1 = nullptr;
    std::atomic<IDXGISwapChain*> g_csChain { nullptr }; // the last swap chain given a colour space ...
    std::atomic<int> g_csSpace { DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709 }; // ... and which one
    bool IsHdrSpace(int cs)
    {
        return cs == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020 || cs == DXGI_COLOR_SPACE_RGB_STUDIO_G2084_NONE_P2020 ||
               cs == DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709;
    }
    bool g_hooked = false;
    bool g_hookTried = false;

    std::atomic<bool> g_active { false };
    std::atomic<bool> g_flush { false };
    std::atomic<HWND> g_root { nullptr };
    std::atomic<int> g_delayMs { 0 };
    REFERENCE_TIME g_audioApplied = 0;

    void Log(const char* fmt, ...)
    {
        wchar_t path[MAX_PATH];
        GetTempPathW(MAX_PATH, path);
        wcscat_s(path, L"mpc-hc-tv-laser.log");
        FILE* fp = nullptr;
        if (_wfopen_s(&fp, path, L"a") != 0 || !fp) {
            return;
        }
        fprintf(fp, "%llu ", GetTickCount64());
        va_list args;
        va_start(args, fmt);
        vfprintf(fp, fmt, args);
        va_end(args);
        fputc('\n', fp);
        fclose(fp);
    }

    // The projector's dynamic laser dimming (DBLE), as a model. The method, the measured values and the
    // curves are those of ClipGuard (github.com/peterbiancardi-fenceman, GPL-3), measured on a Titan Noir
    // Max with firmware V1.3.38:
    //  - DBLE goes by the brightest 0.05 % of the picture (its brightest channel as a signal level p);
    //    smaller lights are ignored, except a tiny near-white one (0.02 % at 250 or more, not warm),
    //    which counts as p = 0.94 on High (Low: full); measured per cell as ClipGuard does (see kMeasureCs)
    //  - the model steps in real time (ClipGuard steps 1/24 s per video frame: the same for 24p films)
    //  - the laser heads for p ^ 2.15 (High) / p ^ 1.08 (Low), never below about 23 %
    //  - up: a measured S-shaped rise, 1.3 s (High) / 2.6 s (Low) from 25 % to full, shorter from higher;
    //    down: a steady fall reaching the new level in 2.3 s
    //  - the picture is driven harder to make up for the dimmed laser: anything above
    //    laser ^ (1 / 2.15) (both modes) clips until the laser has caught up
    //  - small wobbles of p (under 3 %) are ignored, bigger changes followed over about half a second; a
    //    scene cut (the average level 4 x up or down) jumps straight to the new shot's level
    struct DbleModel {
        const char* name;
        double floor, targetExp, riseSec;
        double whiteP; // what a tiny near-white light counts as
    };
    const DbleModel kDble[2] = {
        { "High", 0.23, 2.15, 1.3, 0.94 },
        { "Low", 0.235, 1.08, 2.6, 1.0 },
    };
    const double kCeilGamma = 2.15;      // the projector's measured gamma: ceiling = laser ^ (1 / this)
    const double kFallSec = 2.3;
    const double kKneeOfCeiling = 0.75;  // the roll-off starts at 3/4 of the ceiling
    const double kWhiteArea = 0.0002;    // tiny near-white light counted after all
    const double kWhiteMin = 250.0 / 255.0;
    const double kHold = 0.03;           // p wobbles under this are ignored ...
    const double kFollow = 0.15;         // ... bigger changes followed at this share per film frame (1/24 s)
    const double kCutRatio = 4.0;        // average level jumping 4 x (either way) = a scene cut
    const double kCutMinMean = 0.002;    // ... when either is above 0.2 %

    // The measured rise: share of the way from the start level to full, by share of the rise time
    double RiseShape(double u)
    {
        static const double tu[] = { 0.0, 0.12, 0.375, 0.625, 0.875, 1.0 };
        static const double ts[] = { 0.0, 0.0, 0.27, 0.59, 0.95, 1.0 };
        if (u <= 0.0) {
            return 0.0;
        }
        for (int i = 1; i < 6; i++) {
            if (u <= tu[i]) {
                return ts[i - 1] + (ts[i] - ts[i - 1]) * (u - tu[i - 1]) / (tu[i] - tu[i - 1]);
            }
        }
        return 1.0;
    }

    struct LaserSim {
        double laser = 1.0, ps = 1.0;            // the laser, and the smoothed DBLE level
        double riseFrom = 1.0, riseT = 0.0, riseDur = 0.0, fallFrom = 1.0;
        bool rising = false, falling = false;
        void Step(const DbleModel& m, double p, bool cut, double dt)
        {
            if (cut) {
                ps = p;
            } else if (std::abs(p - ps) > kHold) {
                ps += (1.0 - std::pow(1.0 - kFollow, dt * 24.0)) * (p - ps);
            }
            const double target = std::clamp(std::pow(std::max(0.0, ps), m.targetExp), m.floor, 1.0);
            if (target < laser - 0.001) {
                rising = false;
                if (!falling) {
                    falling = true;
                    fallFrom = laser;
                }
                laser = std::max(target, laser - std::max(0.02, (fallFrom - target) / kFallSec) * dt);
            } else if (target > laser + 0.001) {
                falling = false;
                if (!rising) {
                    rising = true;
                    riseFrom = laser;
                    riseT = 0.0;
                    const double a = (1.0 - riseFrom) / 0.75;
                    riseDur = std::max(0.1, m.riseSec * a * a);
                }
                riseT += dt;
                laser = std::min(target, riseFrom + (1.0 - riseFrom) * RiseShape(riseT / riseDur));
                if (laser >= target - 0.001) {
                    rising = false;
                }
            } else {
                rising = falling = false;
            }
        }
        double Ceiling() const
        {
            return laser < 0.995 ? std::pow(laser, 1.0 / kCeilGamma) : 1.0;
        }
    };

    struct Reading {
        int seq = -1;
        float mean = 0.0f, hi = 0.0f, top = 0.0f, white = 0.0f; // white: share of near-white samples
    };

    // What to do to the frame being sent: its brightest channel above `knee` rolled off so that full
    // white lands on `ceil` (a fixed curve, so a level always comes out the same; one gain for all three
    // channels: colours stay)
    struct Correction {
        bool on = false;
        float knee = 0.0f, peak = 1.0f, ceil = 1.0f;
        float keep = 2.0f; // while the laser rises: pixels at the level DBLE goes by keep theirs (2 = none)
    };
    const int kReadings = 64;

    // What the model gave over the last second, per mode
    struct SimLog {
        double minLaser = 1.0, minCeil = 1.0, maxOver = 0.0;
        int clipped = 0;
    };

    // The correction: a full-screen triangle drawing the frame back with the highlights rolled off.
    // Signal values (the power-law curve) are scaled by one gain, so the colour ratios stay in linear light too.
    const char kCorrectShader[] =
        "Texture2D<float4> src : register(t0);\n"
        "cbuffer C : register(b0) { float knee; float peak; float ceil; float linearIn; float view; float halfW; float keep; float pad; };\n"
        "float4 vs(uint id : SV_VertexID) : SV_Position\n"
        "{\n"
        "    float2 uv = float2((id << 1) & 2, id & 2);\n"
        "    return float4(uv * float2(2, -2) + float2(-1, 1), 0, 1);\n"
        "}\n"
        "float4 ps(float4 pos : SV_Position) : SV_Target\n"
        "{\n"
        "    float4 c = src.Load(int3(pos.xy, 0));\n"
        "    // split screen: the left half as it comes, a thin line, the right half guarded\n"
        "    if (view > 1.5) {\n"
        "        if (abs(pos.x - halfW) < 1.0) { return float4(linearIn > 0.5 ? 0.22 : 0.5, linearIn > 0.5 ? 0.22 : 0.5, linearIn > 0.5 ? 0.22 : 0.5, c.a); }\n"
        "        if (pos.x < halfW) { return c; }\n"
        "    }\n"
        "    float3 s = linearIn > 0.5 ? pow(max(c.rgb, 0), 1.0 / 2.2) : c.rgb;\n"
        "    float m = max(s.r, max(s.g, s.b));\n"
        "    if (m > knee) {\n"
        "        float t = (m - knee) / (peak - knee);\n"
        "        float r = (ceil - knee) / (peak - knee);\n"
        "        float m2 = knee + (peak - knee) * t / (1.0 + t * (1.0 / r - 1.0));\n"
        "        // while the laser climbs, the pixels at the level DBLE goes by keep it (faded in over 0.03 below),\n"
        "        // so the projector still sees what brings its laser up (ClipGuard's RampKeep)\n"
        "        m2 = lerp(m2, m, smoothstep(keep - 0.06, keep - 0.03, m));\n"
        "        s *= m2 / m;\n"
        "        // the areas view: pixels lowered 3-10 % yellow, 10-25 % red, more blue (tinted, keeping the detail)\n"
        "        float ratio = m2 / m;\n"
        "        if (view > 0.5 && view < 1.5 && ratio < 0.97) {\n"
        "            float3 tint = ratio > 0.90 ? float3(1, 1, 0) : (ratio > 0.75 ? float3(1, 0, 0) : float3(0, 0.3, 1));\n"
        "            float g = dot(s, float3(0.2126, 0.7152, 0.0722));\n"
        "            s = lerp(s, tint * (0.35 + 0.65 * g), 0.8);\n"
        "        }\n"
        "    }\n"
        "    c.rgb = linearIn > 0.5 ? pow(s, 2.2) : s;\n"
        "    return c;\n"
        "}\n";

    // -1 = measure and log only, 0 = guard for DBLE High, 1 = for DBLE Low
    std::atomic<int> g_mode { 0 };
    std::atomic<int> g_view { 0 }; // LaserView: 0 normal, 1 corrected areas in colour, 2 split screen

    // Everything kept per renderer device / picture size (only the player's own swap chain gets here)
    struct State {
        CComPtr<ID3D11Device> dev;
        UINT w = 0, h = 0;
        DXGI_FORMAT fmt = DXGI_FORMAT_UNKNOWN;
        // look-ahead: the last frames, oldest shown
        std::vector<CComPtr<ID3D11Texture2D>> ring;
        int head = -1, filled = 0, delayFrames = 0;
        int ringTried = -1; // the delay (in presents) the buffer was last made for
        double ringInterval = 0.0; // ... and the refresh interval it was made for
        // measurement: the frame scaled down on the GPU (mip chain), read back two presents later
        CComPtr<ID3D11Texture2D> mip;
        CComPtr<ID3D11ShaderResourceView> mipSrv;
        CComPtr<ID3D11Texture2D> staging[3];
        UINT level = 0, lw = 0, lh = 0;
        int stage = 0, staged = 0;
        bool canMeasure = false;
        // measurement on the GPU (preferred): a compute shader samples a grid of the frame and counts
        // the brightest channel of every sample into a histogram, plus the sum of the brightness
        bool useCs = false;
        UINT gw = 0, gh = 0;
        CComPtr<ID3D11Texture2D> src;
        CComPtr<ID3D11ShaderResourceView> srcSrv;
        CComPtr<ID3D11Buffer> hist, cb;
        CComPtr<ID3D11UnorderedAccessView> histUav;
        CComPtr<ID3D11Buffer> histStaging[3];
        CComPtr<ID3D11SamplerState> smp;
        CComPtr<ID3D11ComputeShader> cs;
        int stagingSeq[3] = { -1, -1, -1 }; // which present each read-back copy is of
        // the readings of the last presents (by present number) and the model fed with the shown frames
        Reading readings[kReadings];
        Reading lastReading;
        double lastMean = -1.0;
        LaserSim sim[2];
        SimLog simLog[2];
        int cuts = 0, unknownShown = 0;
        // the correction pass, drawn in a pipeline state of its own (the renderer's stays untouched)
        bool canCorrect = false, correctTried = false;
        CComPtr<ID3DDeviceContextState> drawState;
        CComPtr<ID3D11VertexShader> vs;
        CComPtr<ID3D11PixelShader> ps;
        CComPtr<ID3D11Buffer> drawCb;
        int corrected = 0, kept = 0; // kept: of those, with the keep band (laser rising)
        double minCorrCeil = 1.0;
        // HDR output (see IsHdrSpace): the display's colour space, checked once a second
        ULONGLONG outputCheckAt = 0;
        bool outputHdr = false, hdr = false;
        // present timing
        LARGE_INTEGER last {};
        double intervalMs = 0.0;
        int presents = 0, offBeat = 0;
        // readings, logged about once a second
        ULONGLONG logAt = 0;
        int logFrames = 0, logMeasured = 0;
        double sumMean = 0.0, maxMean = 0.0, maxPeak = 0.0, minMean = 1e9;
        double sumHi = 0.0, maxHi = 0.0, minHi = 1e9;
    };
    State g_s;
    std::mutex g_lock;

    void ResetState()
    {
        g_s = State();
    }

    // A texel of the scaled-down picture as R, G, B in 0..1 (signal values; FP16 = linear scRGB)
    bool ReadTexel(DXGI_FORMAT fmt, const BYTE* p, float rgb[3], bool& linear)
    {
        linear = false;
        switch (fmt) {
            case DXGI_FORMAT_R10G10B10A2_UNORM: {
                const UINT32 v = *reinterpret_cast<const UINT32*>(p);
                rgb[0] = (v & 1023) / 1023.0f;
                rgb[1] = ((v >> 10) & 1023) / 1023.0f;
                rgb[2] = ((v >> 20) & 1023) / 1023.0f;
                return true;
            }
            case DXGI_FORMAT_B8G8R8A8_UNORM:
            case DXGI_FORMAT_B8G8R8X8_UNORM:
                rgb[0] = p[2] / 255.0f;
                rgb[1] = p[1] / 255.0f;
                rgb[2] = p[0] / 255.0f;
                return true;
            case DXGI_FORMAT_R8G8B8A8_UNORM:
                rgb[0] = p[0] / 255.0f;
                rgb[1] = p[1] / 255.0f;
                rgb[2] = p[2] / 255.0f;
                return true;
            case DXGI_FORMAT_R16G16B16A16_FLOAT: {
                const UINT16* hv = reinterpret_cast<const UINT16*>(p);
                for (int i = 0; i < 3; i++) {
                    const UINT16 hh = hv[i];
                    const UINT32 sign = (hh >> 15) & 1, exp = (hh >> 10) & 31, man = hh & 1023;
                    float f;
                    if (exp == 0) {
                        f = std::ldexp(static_cast<float>(man), -24);
                    } else if (exp == 31) {
                        f = 65504.0f;
                    } else {
                        f = std::ldexp(static_cast<float>(man | 1024), static_cast<int>(exp) - 25);
                    }
                    rgb[i] = sign ? -f : f;
                }
                linear = true;
                return true;
            }
            default:
                return false;
        }
    }

    // The measuring shader, ClipGuard's per-cell measurement: the frame as a grid of 128 x 72 cells, 8 x 8
    // samples each (bilinear). Per cell: the mean brightness in linear light (BT.709 weights, as theirs),
    // the brightest sample (strongest channel, signal), and, for a cell peaking above the highlight start,
    // its flat core (samples within 0.01 of its peak: the area DBLE counts at that level) and how warm its
    // bright half is ((red - blue) / red of the samples at half its peak or more). One thread per cell,
    // written as 4 floats: mean, peak, warmth, core samples.
    const char kMeasureCs[] =
        "Texture2D<float4> src : register(t0);\n"
        "SamplerState smp : register(s0);\n"
        "RWByteAddressBuffer outb : register(u0);\n"
        "cbuffer C : register(b0) { uint cx; uint cy; float mknee; uint linearIn; float2 cellUV; float2 pad; };\n"
        "float3 Sig(float3 c) { return linearIn ? pow(max(c, 0), 1.0 / 2.2) : c; }\n"
        "[numthreads(8, 8, 1)]\n"
        "void main(uint3 id : SV_DispatchThreadID)\n"
        "{\n"
        "    if (id.x >= cx || id.y >= cy) { return; }\n"
        "    const float2 origin = float2(id.xy) * cellUV;\n"
        "    float sumL = 0.0, maxS = 0.0;\n"
        "    [loop] for (int y = 0; y < 8; y++) {\n"
        "        [loop] for (int x = 0; x < 8; x++) {\n"
        "            const float3 c = saturate(Sig(src.SampleLevel(smp, origin + (float2(x, y) + 0.5) * (cellUV / 8.0), 0).rgb));\n"
        "            sumL += dot(pow(c, 2.2), float3(0.2126, 0.7152, 0.0722));\n"
        "            maxS = max(maxS, max(c.r, max(c.g, c.b)));\n"
        "        }\n"
        "    }\n"
        "    float flat = 0.0, sumR = 0.0, sumB = 0.0;\n"
        "    if (maxS > min(mknee, 0.75)) {\n"
        "        [loop] for (int y2 = 0; y2 < 8; y2++) {\n"
        "            [loop] for (int x2 = 0; x2 < 8; x2++) {\n"
        "                const float3 c = saturate(Sig(src.SampleLevel(smp, origin + (float2(x2, y2) + 0.5) * (cellUV / 8.0), 0).rgb));\n"
        "                const float m = max(c.r, max(c.g, c.b));\n"
        "                if (m >= maxS - 0.01) { flat += 1.0; }\n"
        "                if (m >= 0.5 * maxS) { sumR += c.r; sumB += c.b; }\n"
        "            }\n"
        "        }\n"
        "    }\n"
        "    const float warm = sumR > 0.0 ? floor(saturate((sumR - sumB) / sumR) * 99.0 + 0.5) / 99.0 : 0.0;\n"
        "    outb.Store4((id.y * cx + id.x) * 16, asuint(float4(sumL / 64.0, maxS, warm, flat)));\n"
        "}\n";
    const UINT kCellsX = 128, kCellsY = 72;
    const UINT kHistBytes = kCellsX * kCellsY * 16;
    const double kBrightArea = 0.0005;    // DBLE counts the brightest 0.05 % of the picture
    const float kHighlightStart = 0.40f;  // ClipGuard's "Highlight start" default: cells peaking at or below it count nothing
    const float kContent = 0.04f;         // a cell row / column with nothing above this is a black bar

    CComPtr<ID3DBlob> g_csBlob; // compiled once
    bool g_csTried = false;

    bool CompileMeasureCs()
    {
        if (g_csTried) {
            return g_csBlob != nullptr;
        }
        g_csTried = true;
        HMODULE comp = LoadLibraryExW(L"d3dcompiler_47.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        auto compile = comp ? reinterpret_cast<pD3DCompile>(GetProcAddress(comp, "D3DCompile")) : nullptr;
        if (!compile) {
            Log("measure: no d3dcompiler_47.dll");
            return false;
        }
        CComPtr<ID3DBlob> err;
        if (FAILED(compile(kMeasureCs, sizeof(kMeasureCs) - 1, "laser-measure", nullptr, nullptr, "main", "cs_5_0",
                           D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &g_csBlob, &err))) {
            Log("measure: shader doesn't compile: %s", err ? static_cast<const char*>(err->GetBufferPointer()) : "?");
            g_csBlob.Release();
            return false;
        }
        return true;
    }

    // The shader way of measuring; false = use the scaled-down copy instead
    bool SetupMeasureCs(ID3D11Device* dev, const D3D11_TEXTURE2D_DESC& bd)
    {
        if (dev->GetFeatureLevel() < D3D_FEATURE_LEVEL_11_0 || bd.SampleDesc.Count != 1 || !CompileMeasureCs()) {
            return false;
        }
        if (FAILED(dev->CreateComputeShader(g_csBlob->GetBufferPointer(), g_csBlob->GetBufferSize(), nullptr, &g_s.cs))) {
            Log("measure: can't create the shader");
            return false;
        }
        // a copy of the frame the shader can read (the swap chain's own buffer usually can't be)
        D3D11_TEXTURE2D_DESC td = {};
        td.Width = bd.Width;
        td.Height = bd.Height;
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = bd.Format;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(dev->CreateTexture2D(&td, nullptr, &g_s.src)) || FAILED(dev->CreateShaderResourceView(g_s.src, nullptr, &g_s.srcSrv))) {
            Log("measure: format %d can't be read by a shader", bd.Format);
            return false;
        }
        g_s.gw = kCellsX;
        g_s.gh = kCellsY;
        D3D11_BUFFER_DESC hd = {};
        hd.ByteWidth = kHistBytes;
        hd.Usage = D3D11_USAGE_DEFAULT;
        hd.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
        hd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
        D3D11_UNORDERED_ACCESS_VIEW_DESC ud = {};
        ud.Format = DXGI_FORMAT_R32_TYPELESS;
        ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
        ud.Buffer.NumElements = kHistBytes / 4;
        ud.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
        if (FAILED(dev->CreateBuffer(&hd, nullptr, &g_s.hist)) || FAILED(dev->CreateUnorderedAccessView(g_s.hist, &ud, &g_s.histUav))) {
            Log("measure: can't create the result buffer");
            return false;
        }
        D3D11_BUFFER_DESC sd = {};
        sd.ByteWidth = kHistBytes;
        sd.Usage = D3D11_USAGE_STAGING;
        sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        for (auto& st : g_s.histStaging) {
            if (FAILED(dev->CreateBuffer(&sd, nullptr, &st))) {
                Log("measure: can't create the read-back buffers");
                return false;
            }
        }
        struct {
            UINT cx, cy;
            float knee;
            UINT linearIn;
            float cellU, cellV, pad1, pad2;
        } c = { kCellsX, kCellsY, kHighlightStart, bd.Format == DXGI_FORMAT_R16G16B16A16_FLOAT ? 1u : 0u, 1.0f / kCellsX, 1.0f / kCellsY, 0, 0 };
        D3D11_BUFFER_DESC cd = {};
        cd.ByteWidth = sizeof(c);
        cd.Usage = D3D11_USAGE_IMMUTABLE;
        cd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        D3D11_SUBRESOURCE_DATA init = { &c, 0, 0 };
        D3D11_SAMPLER_DESC smd = {};
        smd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        smd.AddressU = smd.AddressV = smd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        smd.MaxLOD = D3D11_FLOAT32_MAX;
        if (FAILED(dev->CreateBuffer(&cd, &init, &g_s.cb)) || FAILED(dev->CreateSamplerState(&smd, &g_s.smp))) {
            Log("measure: can't create the shader settings");
            return false;
        }
        g_s.useCs = true;
        g_s.canMeasure = true;
        Log("measure: %ux%u format %d, %ux%u cells of 8 x 8 samples (ClipGuard's measurement)", bd.Width, bd.Height, bd.Format,
            g_s.gw, g_s.gh);
        return true;
    }

    // (Re)creates the measurement resources for this device / size / format
    void SetupMeasure(ID3D11Device* dev, const D3D11_TEXTURE2D_DESC& bd)
    {
        if (SetupMeasureCs(dev, bd)) {
            return;
        }
        // no shader: drop what was made for it, measure from a scaled-down copy (average and brightest
        // cell only)
        g_s.cs.Release();
        g_s.src.Release();
        g_s.srcSrv.Release();
        g_s.hist.Release();
        g_s.histUav.Release();
        for (auto& st : g_s.histStaging) {
            st.Release();
        }
        g_s.cb.Release();
        g_s.smp.Release();
        UINT support = 0;
        if (FAILED(dev->CheckFormatSupport(bd.Format, &support)) || !(support & D3D11_FORMAT_SUPPORT_MIP_AUTOGEN) || bd.SampleDesc.Count != 1) {
            Log("measure: format %d can't be scaled down on the GPU (support 0x%x, samples %u): readings off", bd.Format, support, bd.SampleDesc.Count);
            return;
        }
        D3D11_TEXTURE2D_DESC md = {};
        md.Width = bd.Width;
        md.Height = bd.Height;
        md.MipLevels = 0; // the whole chain
        md.ArraySize = 1;
        md.Format = bd.Format;
        md.SampleDesc.Count = 1;
        md.Usage = D3D11_USAGE_DEFAULT;
        md.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        md.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
        if (FAILED(dev->CreateTexture2D(&md, nullptr, &g_s.mip)) || FAILED(dev->CreateShaderResourceView(g_s.mip, nullptr, &g_s.mipSrv))) {
            Log("measure: can't create the scaled-down copy");
            g_s.mip.Release();
            return;
        }
        // the first level at most 160 wide (about 120 x 68 for 3840 x 2160: cells of 32 x 32 pixels)
        UINT level = 0;
        while ((bd.Width >> level) > 160 && (bd.Width >> level) > 1) {
            level++;
        }
        g_s.level = level;
        g_s.lw = std::max<UINT>(1, bd.Width >> level);
        g_s.lh = std::max<UINT>(1, bd.Height >> level);
        D3D11_TEXTURE2D_DESC sd = {};
        sd.Width = g_s.lw;
        sd.Height = g_s.lh;
        sd.MipLevels = 1;
        sd.ArraySize = 1;
        sd.Format = bd.Format;
        sd.SampleDesc.Count = 1;
        sd.Usage = D3D11_USAGE_STAGING;
        sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        for (auto& st : g_s.staging) {
            if (FAILED(dev->CreateTexture2D(&sd, nullptr, &st))) {
                Log("measure: can't create the read-back copies");
                return;
            }
        }
        g_s.canMeasure = true;
        Log("measure: %ux%u format %d, read back at level %u (%ux%u)", bd.Width, bd.Height, bd.Format, level, g_s.lw, g_s.lh);
    }

    // The look-ahead buffer for the wanted delay (in presents)
    void SetupRing(ID3D11Device* dev, const D3D11_TEXTURE2D_DESC& bd, int frames)
    {
        g_s.ring.clear();
        g_s.head = -1;
        g_s.filled = 0;
        g_s.delayFrames = 0;
        if (frames <= 0) {
            return;
        }
        D3D11_TEXTURE2D_DESC rd = {};
        rd.Width = bd.Width;
        rd.Height = bd.Height;
        rd.MipLevels = 1;
        rd.ArraySize = 1;
        rd.Format = bd.Format;
        rd.SampleDesc = bd.SampleDesc;
        rd.Usage = D3D11_USAGE_DEFAULT;
        rd.BindFlags = D3D11_BIND_SHADER_RESOURCE; // the correction reads the held frame directly
        for (int i = 0; i <= frames; i++) {
            CComPtr<ID3D11Texture2D> t;
            if (i == 0 && FAILED(dev->CreateTexture2D(&rd, nullptr, &t))) {
                rd.BindFlags = 0; // copies only, no correction of held frames
                t.Release();
            }
            if (!t && FAILED(dev->CreateTexture2D(&rd, nullptr, &t))) {
                Log("delay: can't keep %d frames of %ux%u (out of video memory?): no delay", frames + 1, bd.Width, bd.Height);
                g_s.ring.clear();
                return;
            }
            g_s.ring.push_back(t);
        }
        g_s.delayFrames = frames;
        Log("delay: %d presents of %.2f ms = %.0f ms", frames, g_s.intervalMs, frames * g_s.intervalMs);
    }

    // A reading of one frame, for the log (hi < 0: not known)
    void Accumulate(double mean, double peak, double hi)
    {
        g_s.logMeasured++;
        g_s.sumMean += mean;
        g_s.maxMean = std::max(g_s.maxMean, mean);
        g_s.minMean = std::min(g_s.minMean, mean);
        g_s.maxPeak = std::max(g_s.maxPeak, peak);
        if (hi >= 0.0) {
            g_s.sumHi += hi;
            g_s.maxHi = std::max(g_s.maxHi, hi);
            g_s.minHi = std::min(g_s.minHi, hi);
        }
    }

    void MeasureCs(ID3D11DeviceContext* ctx, ID3D11Texture2D* back)
    {
        // this frame: copy, count on the GPU, queue a copy of the counts
        ctx->CopyResource(g_s.src, back);
        const UINT zero[4] = {};
        ctx->ClearUnorderedAccessViewUint(g_s.histUav, zero);
        // the renderer's compute settings, put back afterwards (it may count on them staying)
        CComPtr<ID3D11ComputeShader> oCs;
        CComPtr<ID3D11ShaderResourceView> oSrv;
        CComPtr<ID3D11UnorderedAccessView> oUav;
        CComPtr<ID3D11Buffer> oCb;
        CComPtr<ID3D11SamplerState> oSmp;
        ctx->CSGetShader(&oCs, nullptr, nullptr);
        ctx->CSGetShaderResources(0, 1, &oSrv);
        ctx->CSGetUnorderedAccessViews(0, 1, &oUav);
        ctx->CSGetConstantBuffers(0, 1, &oCb);
        ctx->CSGetSamplers(0, 1, &oSmp);

        ID3D11ShaderResourceView* srv = g_s.srcSrv;
        ID3D11UnorderedAccessView* uav = g_s.histUav;
        ID3D11Buffer* cb = g_s.cb;
        ID3D11SamplerState* smp = g_s.smp;
        ctx->CSSetShader(g_s.cs, nullptr, 0);
        ctx->CSSetShaderResources(0, 1, &srv);
        ctx->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
        ctx->CSSetConstantBuffers(0, 1, &cb);
        ctx->CSSetSamplers(0, 1, &smp);
        ctx->Dispatch((g_s.gw + 7) / 8, (g_s.gh + 7) / 8, 1);

        ID3D11ShaderResourceView* rSrv = oSrv;
        ID3D11UnorderedAccessView* rUav = oUav;
        ID3D11Buffer* rCb = oCb;
        ID3D11SamplerState* rSmp = oSmp;
        const UINT keepCount = static_cast<UINT>(-1);
        ctx->CSSetShader(oCs, nullptr, 0);
        ctx->CSSetShaderResources(0, 1, &rSrv);
        ctx->CSSetUnorderedAccessViews(0, 1, &rUav, &keepCount);
        ctx->CSSetConstantBuffers(0, 1, &rCb);
        ctx->CSSetSamplers(0, 1, &rSmp);

        const int write = g_s.stage;
        ctx->CopyResource(g_s.histStaging[write], g_s.hist);
        g_s.stagingSeq[write] = g_s.presents;
        g_s.stage = (write + 1) % 3;
        g_s.staged++;
        if (g_s.staged < 3) {
            return;
        }
        // read the counts queued two presents ago (never waits for the GPU)
        D3D11_MAPPED_SUBRESOURCE m;
        if (FAILED(ctx->Map(g_s.histStaging[g_s.stage], 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m))) {
            return;
        }
        // As ClipGuard reads it: the picture area (black bars trimmed: outer rows / columns with no cell
        // above kContent), the mean brightness over it, and DBLE's level: walking down from the top, the
        // level where the cells' flat cores (each counted at its cell's peak, as a share of the cell) add
        // up to 0.05 % of the picture. Near-white cores (peak 250 or more, not warm) are added up too.
        const float* d = static_cast<const float*>(m.pData);
        const int cxN = static_cast<int>(g_s.gw), cyN = static_cast<int>(g_s.gh);
        auto cell = [&](int x, int y, int ch) { return d[(static_cast<size_t>(y) * cxN + x) * 4 + ch]; };
        bool rowHas[kCellsY] = {}, colHas[kCellsX] = {};
        for (int y = 0; y < cyN; y++) {
            for (int x = 0; x < cxN; x++) {
                if (cell(x, y, 1) > kContent) {
                    rowHas[y] = colHas[x] = true;
                }
            }
        }
        int y0 = 0, y1 = cyN - 1, x0 = 0, x1 = cxN - 1;
        while (y0 < cyN && !rowHas[y0]) { y0++; }
        while (y1 >= 0 && !rowHas[y1]) { y1--; }
        while (x0 < cxN && !colHas[x0]) { x0++; }
        while (x1 >= 0 && !colHas[x1]) { x1--; }
        double sum = 0.0;
        float nearPeak[256] = {};
        float whiteArea = 0.0f, framePeak = 0.0f;
        int n = 0;
        for (int y = y0; y <= y1; y++) {
            for (int x = x0; x <= x1; x++) {
                const float peak = cell(x, y, 1);
                const float core = cell(x, y, 3) / 64.0f;
                sum += cell(x, y, 0);
                framePeak = std::max(framePeak, peak);
                nearPeak[std::clamp(static_cast<int>(peak * 255.0f + 0.5f), 0, 255)] += core;
                if (peak >= static_cast<float>(kWhiteMin) && cell(x, y, 2) <= 0.1f) {
                    whiteArea += core;
                }
                n++;
            }
        }
        ctx->Unmap(g_s.histStaging[g_s.stage], 0);
        const float want = static_cast<float>(kBrightArea) * std::max(n, 1);
        float acc = 0.0f;
        int b = 255;
        for (; b > 0; b--) {
            acc += nearPeak[b];
            if (acc >= want) {
                break;
            }
        }
        const double mean = n ? sum / n : 0.0;
        const double hi = b / 255.0;
        const double white = n ? whiteArea / n : 0.0;
        Accumulate(mean, framePeak, hi);
        const int topBin = static_cast<int>(std::lround(framePeak * 1023.0));
        const int seq = g_s.stagingSeq[g_s.stage];
        if (seq >= 0) {
            Reading& r = g_s.readings[seq % kReadings];
            r.seq = seq;
            r.mean = static_cast<float>(mean);
            r.hi = static_cast<float>(hi);
            r.top = static_cast<float>(std::max(0, topBin) / 1023.0);
            r.white = static_cast<float>(white);
            g_s.lastReading = r;
        }
    }

    // The model, one step per present, fed with the frame that goes to the projector in it (shownSeq).
    // Its reading is there when the look-ahead is at least two presents (the read-back lag); otherwise
    // the newest one stands in. The frame then gets the correction the modelled laser calls for.
    Correction Simulate(int shownSeq, double dt, int mode)
    {
        Correction corr;
        Reading r = g_s.readings[((shownSeq % kReadings) + kReadings) % kReadings];
        if (r.seq != shownSeq) {
            if (g_s.lastReading.seq < 0) {
                return corr;
            }
            r = g_s.lastReading;
            g_s.unknownShown++;
        }
        const double mean = r.mean;
        const bool cut = g_s.lastMean >= 0.0 && std::max(mean, g_s.lastMean) > kCutMinMean &&
                         (mean > g_s.lastMean * kCutRatio || mean * kCutRatio < g_s.lastMean);
        if (cut) {
            g_s.cuts++;
        }
        g_s.lastMean = mean;
        for (int i = 0; i < 2; i++) {
            const DbleModel& m = kDble[i];
            SimLog& lg = g_s.simLog[i];
            // the level DBLE goes by: the brightest 0.05 %, or a tiny near-white light
            const double p = r.white >= kWhiteArea ? std::max(static_cast<double>(r.hi), m.whiteP) : r.hi;
            g_s.sim[i].Step(m, p, cut, dt);
            // as sent: how far the brightest part goes over what the laser can show now
            const double ceil = g_s.sim[i].Ceiling();
            const double over = r.top - ceil;
            if (over > 0.005) {
                lg.clipped++;
            }
            lg.maxOver = std::max(lg.maxOver, over);
            lg.minLaser = std::min(lg.minLaser, g_s.sim[i].laser);
            lg.minCeil = std::min(lg.minCeil, ceil);
            // the correction: a fixed curve from the knee, full white landing on the ceiling;
            // the squeeze, as ClipGuard's: only while the ceiling is below 0.995 (their shader leaves the frame
            // alone when its peak, fixed at 1, is within 0.005 of it), on every frame (any pixel may need it)
            if (i == mode && ceil < 0.995) {
                corr.on = true;
                corr.ceil = static_cast<float>(ceil);
                corr.knee = static_cast<float>(kKneeOfCeiling * ceil);
                corr.peak = 1.0f;
                corr.keep = g_s.sim[i].rising ? static_cast<float>(g_s.sim[i].ps) : 2.0f;
            }
        }
        return corr;
    }

    bool SetupCorrect(ID3D11Device* dev)
    {
        g_s.correctTried = true;
        CComQIPtr<ID3D11Device1> dev1(dev);
        HMODULE comp = LoadLibraryExW(L"d3dcompiler_47.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        auto compile = comp ? reinterpret_cast<pD3DCompile>(GetProcAddress(comp, "D3DCompile")) : nullptr;
        if (!dev1 || !compile || dev->GetFeatureLevel() < D3D_FEATURE_LEVEL_10_0) {
            Log("correct: needs Direct3D 11.1 and d3dcompiler_47.dll: correction off");
            return false;
        }
        CComPtr<ID3DBlob> vsb, psb, err;
        if (FAILED(compile(kCorrectShader, sizeof(kCorrectShader) - 1, "laser-correct", nullptr, nullptr, "vs", "vs_4_0", 0, 0, &vsb, &err)) ||
                FAILED(compile(kCorrectShader, sizeof(kCorrectShader) - 1, "laser-correct", nullptr, nullptr, "ps", "ps_4_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &psb, &err))) {
            Log("correct: shader doesn't compile: %s", err ? static_cast<const char*>(err->GetBufferPointer()) : "?");
            return false;
        }
        const D3D_FEATURE_LEVEL fl = dev->GetFeatureLevel();
        D3D11_BUFFER_DESC cd = {};
        cd.ByteWidth = 32;
        cd.Usage = D3D11_USAGE_DYNAMIC;
        cd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        cd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (FAILED(dev->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, &g_s.vs)) ||
                FAILED(dev->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, &g_s.ps)) ||
                FAILED(dev->CreateBuffer(&cd, nullptr, &g_s.drawCb)) ||
                FAILED(dev1->CreateDeviceContextState(0, &fl, 1, D3D11_SDK_VERSION, __uuidof(ID3D11Device), nullptr, &g_s.drawState))) {
            Log("correct: can't create the drawing resources: correction off");
            return false;
        }
        g_s.canCorrect = true;
        Log("correct: ready");
        return true;
    }

    // Draws `from` into the swap chain's buffer with the correction (in its own pipeline state)
    void Correct(ID3D11Device* dev, ID3D11DeviceContext* ctx, ID3D11Texture2D* back, ID3D11Texture2D* from, const Correction& c)
    {
        if (!g_s.correctTried) {
            SetupCorrect(dev);
        }
        CComQIPtr<ID3D11DeviceContext1> ctx1(ctx);
        if (!g_s.canCorrect || !ctx1) {
            return;
        }
        CComPtr<ID3D11ShaderResourceView> srv;
        CComPtr<ID3D11RenderTargetView> rtv;
        if (FAILED(dev->CreateShaderResourceView(from, nullptr, &srv)) || FAILED(dev->CreateRenderTargetView(back, nullptr, &rtv))) {
            return;
        }
        CComPtr<ID3DDeviceContextState> prev;
        ctx1->SwapDeviceContextState(g_s.drawState, &prev);
        D3D11_MAPPED_SUBRESOURCE m;
        if (SUCCEEDED(ctx->Map(g_s.drawCb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
            const float v[8] = { c.knee, c.peak, c.ceil, g_s.fmt == DXGI_FORMAT_R16G16B16A16_FLOAT ? 1.0f : 0.0f,
                                 static_cast<float>(g_view.load()), g_s.w * 0.5f, c.keep, 0 };
            memcpy(m.pData, v, sizeof(v));
            ctx->Unmap(g_s.drawCb, 0);
            D3D11_VIEWPORT vp = { 0.0f, 0.0f, static_cast<float>(g_s.w), static_cast<float>(g_s.h), 0.0f, 1.0f };
            ID3D11ShaderResourceView* srvs[] = { srv };
            ID3D11Buffer* cbs[] = { g_s.drawCb };
            ID3D11RenderTargetView* rtvs[] = { rtv };
            ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            ctx->VSSetShader(g_s.vs, nullptr, 0);
            ctx->PSSetShader(g_s.ps, nullptr, 0);
            ctx->PSSetShaderResources(0, 1, srvs);
            ctx->PSSetConstantBuffers(0, 1, cbs);
            ctx->RSSetViewports(1, &vp);
            ctx->OMSetRenderTargets(1, rtvs, nullptr);
            ctx->Draw(3, 0);
            ID3D11ShaderResourceView* none[] = { nullptr };
            ctx->PSSetShaderResources(0, 1, none);
            ctx->OMSetRenderTargets(0, nullptr, nullptr);
        }
        ctx1->SwapDeviceContextState(prev, nullptr);
        g_s.corrected++;
        if (c.keep < 1.5f) {
            g_s.kept++;
        }
        g_s.minCorrCeil = std::min(g_s.minCorrCeil, static_cast<double>(c.ceil));
    }

    void Measure(ID3D11DeviceContext* ctx, ID3D11Texture2D* back)
    {
        if (!g_s.canMeasure) {
            return;
        }
        if (g_s.useCs) {
            MeasureCs(ctx, back);
            return;
        }
        // this frame: scale down on the GPU and queue a copy of the small level
        ctx->CopySubresourceRegion(g_s.mip, 0, 0, 0, 0, back, 0, nullptr);
        ctx->GenerateMips(g_s.mipSrv);
        const int write = g_s.stage;
        ctx->CopySubresourceRegion(g_s.staging[write], 0, 0, 0, 0, g_s.mip, g_s.level, nullptr);
        g_s.stage = (write + 1) % 3;
        g_s.staged++;
        if (g_s.staged < 3) {
            return;
        }
        // read the copy queued two presents ago (never waits for the GPU)
        D3D11_MAPPED_SUBRESOURCE m;
        if (FAILED(ctx->Map(g_s.staging[g_s.stage], 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m))) {
            return;
        }
        const UINT bpp = (g_s.fmt == DXGI_FORMAT_R16G16B16A16_FLOAT) ? 8 : 4;
        double sum = 0.0, peak = 0.0;
        UINT n = 0;
        for (UINT y = 0; y < g_s.lh; y++) {
            const BYTE* row = static_cast<const BYTE*>(m.pData) + static_cast<size_t>(y) * m.RowPitch;
            for (UINT x = 0; x < g_s.lw; x++) {
                float c[3];
                bool linear = false;
                if (!ReadTexel(g_s.fmt, row + x * bpp, c, linear)) {
                    ctx->Unmap(g_s.staging[g_s.stage], 0);
                    return;
                }
                // brightness in linear light, BT.2020 weights (madVR's SDR output after tone mapping);
                // the cell's brightest channel as a signal level
                float l[3];
                for (int i = 0; i < 3; i++) {
                    l[i] = linear ? c[i] : std::pow(std::max(0.0f, c[i]), 2.2f);
                }
                sum += 0.2627 * l[0] + 0.6780 * l[1] + 0.0593 * l[2];
                peak = std::max(peak, static_cast<double>(std::max({ c[0], c[1], c[2] })));
                n++;
            }
        }
        ctx->Unmap(g_s.staging[g_s.stage], 0);
        if (n == 0) {
            return;
        }
        Accumulate(sum / n, peak, -1.0);
    }

    void Process(IDXGISwapChain* sc)
    {
        if (!g_active) {
            return;
        }
        DXGI_SWAP_CHAIN_DESC d = {};
        const HWND root = g_root;
        if (FAILED(sc->GetDesc(&d)) || !root || !d.OutputWindow || ::GetAncestor(d.OutputWindow, GA_ROOT) != root) {
            return; // not the player's picture
        }
        std::lock_guard<std::mutex> lock(g_lock);
        CComPtr<ID3D11Texture2D> back;
        if (FAILED(sc->GetBuffer(0, IID_PPV_ARGS(&back)))) {
            return; // not Direct3D 11 (D3D10 / D3D12 renderers aren't handled)
        }
        CComPtr<ID3D11Device> dev;
        back->GetDevice(&dev);
        CComPtr<ID3D11DeviceContext> ctx;
        dev->GetImmediateContext(&ctx);
        D3D11_TEXTURE2D_DESC bd;
        back->GetDesc(&bd);

        // present timing (one present per refresh with madVR's "present a frame for every VSync")
        LARGE_INTEGER now, freq;
        QueryPerformanceCounter(&now);
        QueryPerformanceFrequency(&freq);
        if (g_s.last.QuadPart) {
            // the refresh interval: one-off hiccups (a seek, a dropped frame) are left out, so the delay
            // in presents stays put; a lasting change (another display mode) still comes through
            const double ms = (now.QuadPart - g_s.last.QuadPart) * 1000.0 / freq.QuadPart;
            if (ms > 1.0 && ms < 200.0) {
                if (g_s.intervalMs <= 0.0 || std::abs(ms - g_s.intervalMs) < g_s.intervalMs * 0.25) {
                    g_s.intervalMs = g_s.intervalMs > 0.0 ? g_s.intervalMs * 0.95 + ms * 0.05 : ms;
                    g_s.offBeat = 0;
                } else if (++g_s.offBeat > 30) {
                    g_s.intervalMs = ms; // half a second at another rate: that's the rate now
                    g_s.offBeat = 0;
                }
            }
        }
        g_s.last = now;
        g_s.presents++;

        if (dev != g_s.dev || bd.Width != g_s.w || bd.Height != g_s.h || bd.Format != g_s.fmt) {
            const double keepInterval = g_s.intervalMs;
            ResetState();
            g_s.dev = dev;
            g_s.w = bd.Width;
            g_s.h = bd.Height;
            g_s.fmt = bd.Format;
            g_s.intervalMs = keepInterval;
            g_s.last = now;
            Log("swap chain: %ux%u format %d, %u buffers, window %p", bd.Width, bd.Height, bd.Format, d.BufferCount, d.OutputWindow);
            SetupMeasure(dev, bd);
        }

        // the delay in presents, once the present interval is known; a clearly different interval
        // (e.g. the display mode changed) sizes the buffer again
        const int delayMs = g_delayMs;
        if (g_s.presents > 60 && g_s.intervalMs > 0.0) { // the first frames after opening come irregularly
            const double exact = delayMs / g_s.intervalMs;
            const int want = delayMs > 0 ? std::clamp(static_cast<int>(std::lround(exact)), 1, 48) : 0;
            // sized once; again only when the refresh rate has clearly changed (15 % or more), and once per
            // size (no retrying a buffer that didn't fit every frame)
            if (want != g_s.ringTried &&
                    (g_s.ringTried < 0 || std::abs(g_s.intervalMs - g_s.ringInterval) > g_s.ringInterval * 0.15)) {
                g_s.ringTried = want;
                g_s.ringInterval = g_s.intervalMs;
                SetupRing(dev, bd, want);
            }
        }
        if (g_flush.exchange(false)) {
            g_s.head = -1;
            g_s.filled = 0;
        }

        Measure(ctx, back);

        // look-ahead: keep this frame, show the one from delayFrames presents ago (right after a flush,
        // the oldest one kept, so the first new frame holds until the buffer has filled)
        int ago = 0;
        ID3D11Texture2D* shown = g_s.useCs ? g_s.src.p : nullptr; // a readable copy of the frame sent now
        if (g_s.delayFrames > 0 && !g_s.ring.empty()) {
            const int n = static_cast<int>(g_s.ring.size());
            g_s.head = (g_s.head + 1) % n;
            ctx->CopyResource(g_s.ring[g_s.head], back);
            g_s.filled = std::min(g_s.filled + 1, n);
            ago = std::min(g_s.delayFrames, g_s.filled - 1);
            if (ago > 0) {
                ID3D11Texture2D* old = g_s.ring[(g_s.head - ago + n) % n];
                ctx->CopyResource(back, old);
                D3D11_TEXTURE2D_DESC od;
                old->GetDesc(&od);
                shown = (od.BindFlags & D3D11_BIND_SHADER_RESOURCE) ? old : nullptr;
            }
        }
        // HDR going out (the swap chain's colour space, or the display in Windows' HDR mode, checked once a
        // second): the model doesn't apply; the laser counts as full and nothing is corrected
        const ULONGLONG nowTick = GetTickCount64();
        if (nowTick - g_s.outputCheckAt >= 1000) {
            g_s.outputCheckAt = nowTick;
            g_s.outputHdr = false;
            CComPtr<IDXGIOutput> out;
            if (SUCCEEDED(sc->GetContainingOutput(&out))) {
                DXGI_OUTPUT_DESC1 od1;
                if (CComQIPtr<IDXGIOutput6> out6 = out; out6 && SUCCEEDED(out6->GetDesc1(&od1))) {
                    g_s.outputHdr = IsHdrSpace(od1.ColorSpace);
                }
            }
        }
        const bool hdr = g_s.outputHdr || (g_csChain == sc && IsHdrSpace(g_csSpace));
        if (hdr != g_s.hdr) {
            g_s.hdr = hdr;
            Log(hdr ? "HDR output (%s): guard stands aside (the model is for an SDR signal)" : "SDR output again (%s): guard back on",
                g_s.outputHdr ? "display in HDR mode" : "swap chain colour space");
        }
        if (hdr) {
            for (auto& s : g_s.sim) {
                s = LaserSim();
            }
        } else {
            const int mode = g_mode;
            const Correction corr = Simulate(g_s.presents - ago, g_s.intervalMs > 0.0 ? g_s.intervalMs / 1000.0 : 1.0 / 60.0, mode);
            if ((corr.on || (g_view == 2 && mode >= 0)) && shown) { // split screen: the line stays when nothing is corrected
                Correct(dev, ctx, back, shown, corr);
            }
        }
        const int mode = g_mode;

        // about once a second: what was measured
        g_s.logFrames++;
        const ULONGLONG t = GetTickCount64();
        if (t - g_s.logAt >= 1000) {
            if (g_s.logMeasured > 0 && g_s.useCs) {
                Log("frames=%d measured=%d interval=%.2fms delay=%d (%.0fms) mean=%.1f%% (min %.1f%%, max %.1f%%) brightest 0.05%%=%.1f%% (min %.1f%%, max %.1f%%) top=%.1f%%",
                    g_s.logFrames, g_s.logMeasured, g_s.intervalMs, g_s.delayFrames, g_s.delayFrames * g_s.intervalMs,
                    100.0 * g_s.sumMean / g_s.logMeasured, 100.0 * g_s.minMean, 100.0 * g_s.maxMean,
                    100.0 * g_s.sumHi / g_s.logMeasured, 100.0 * g_s.minHi, 100.0 * g_s.maxHi, 100.0 * g_s.maxPeak);
            } else if (g_s.logMeasured > 0) {
                Log("frames=%d measured=%d interval=%.2fms delay=%d (%.0fms) mean=%.1f%% (min %.1f%%, max %.1f%%) brightest cell=%.1f%%",
                    g_s.logFrames, g_s.logMeasured, g_s.intervalMs, g_s.delayFrames, g_s.delayFrames * g_s.intervalMs,
                    100.0 * g_s.sumMean / g_s.logMeasured, 100.0 * g_s.minMean, 100.0 * g_s.maxMean, 100.0 * g_s.maxPeak);
            } else {
                Log("frames=%d measured=0 interval=%.2fms delay=%d", g_s.logFrames, g_s.intervalMs, g_s.delayFrames);
            }
            if (g_s.lastReading.seq >= 0) {
                for (int i = 0; i < 2; i++) {
                    SimLog& lg = g_s.simLog[i];
                    Log("  DBLE %s: level %.1f%% laser %.0f%% (min %.0f%%) ceiling min %.1f%%, would clip %d frames (max %.1f%% over)",
                        kDble[i].name, 100.0 * g_s.sim[i].ps, 100.0 * g_s.sim[i].laser, 100.0 * lg.minLaser, 100.0 * lg.minCeil, lg.clipped,
                        100.0 * std::max(0.0, lg.maxOver));
                    lg = SimLog();
                }
                if (g_s.cuts || g_s.unknownShown) {
                    Log("  scene cuts %d, shown frames without their own reading %d", g_s.cuts, g_s.unknownShown);
                }
                if (g_s.corrected) {
                    Log("  corrected %d frames for DBLE %s (lowest ceiling %.1f%%), %d with the keep band (laser rising)", g_s.corrected,
                        kDble[std::max(0, mode)].name, 100.0 * g_s.minCorrCeil, g_s.kept);
                }
                g_s.cuts = g_s.unknownShown = g_s.corrected = g_s.kept = 0;
                g_s.minCorrCeil = 1.0;
            }
            g_s.logAt = t;
            g_s.logFrames = g_s.logMeasured = 0;
            g_s.sumMean = g_s.maxMean = g_s.maxPeak = g_s.sumHi = g_s.maxHi = 0.0;
            g_s.minMean = g_s.minHi = 1e9;
        }
    }

    thread_local int t_depth = 0; // Present1 may call Present inside: act once

    HRESULT STDMETHODCALLTYPE HookSetColorSpace1(IDXGISwapChain3* sc, DXGI_COLOR_SPACE_TYPE cs)
    {
        const HRESULT hr = g_origSetColorSpace1(sc, cs);
        if (SUCCEEDED(hr)) {
            g_csChain = sc;
            g_csSpace = static_cast<int>(cs);
        }
        return hr;
    }

    HRESULT STDMETHODCALLTYPE HookPresent(IDXGISwapChain* sc, UINT sync, UINT flags)
    {
        if (t_depth == 0 && !(flags & DXGI_PRESENT_TEST)) {
            t_depth++;
            try {
                Process(sc);
            } catch (...) {
            }
            t_depth--;
        }
        t_depth++;
        const HRESULT hr = g_origPresent(sc, sync, flags);
        t_depth--;
        return hr;
    }

    HRESULT STDMETHODCALLTYPE HookPresent1(IDXGISwapChain1* sc, UINT sync, UINT flags, const DXGI_PRESENT_PARAMETERS* params)
    {
        if (t_depth == 0 && !(flags & DXGI_PRESENT_TEST)) {
            t_depth++;
            try {
                Process(sc);
            } catch (...) {
            }
            t_depth--;
        }
        t_depth++;
        const HRESULT hr = g_origPresent1(sc, sync, flags, params);
        t_depth--;
        return hr;
    }

    bool PatchEntry(void** table, int index, void* hook, void** orig)
    {
        DWORD old = 0;
        if (!VirtualProtect(&table[index], sizeof(void*), PAGE_READWRITE, &old)) {
            return false;
        }
        *orig = table[index];
        InterlockedExchangePointer(&table[index], hook);
        VirtualProtect(&table[index], sizeof(void*), old, &old);
        return true;
    }

    bool InstallHook()
    {
        HMODULE d3d = LoadLibraryW(L"d3d11.dll");
        auto create = d3d ? reinterpret_cast<PFN_D3D11_CREATE_DEVICE>(GetProcAddress(d3d, "D3D11CreateDevice")) : nullptr;
        if (!create) {
            Log("hook: no d3d11.dll");
            return false;
        }
        CComPtr<ID3D11Device> dev;
        if (FAILED(create(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &dev, nullptr, nullptr)) &&
                FAILED(create(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &dev, nullptr, nullptr))) {
            Log("hook: can't create a Direct3D 11 device");
            return false;
        }
        CComQIPtr<IDXGIDevice> dxgiDev(dev);
        CComPtr<IDXGIAdapter> adapter;
        CComPtr<IDXGIFactory2> factory;
        if (!dxgiDev || FAILED(dxgiDev->GetAdapter(&adapter)) || FAILED(adapter->GetParent(IID_PPV_ARGS(&factory)))) {
            Log("hook: no DXGI factory");
            return false;
        }
        HWND wnd = CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, 16, 16, nullptr, nullptr, nullptr, nullptr);
        DXGI_SWAP_CHAIN_DESC1 sd = {};
        sd.Width = 16;
        sd.Height = 16;
        sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        sd.SampleDesc.Count = 1;
        sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        sd.BufferCount = 2;
        sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        CComPtr<IDXGISwapChain1> sc;
        HRESULT hr = wnd ? factory->CreateSwapChainForHwnd(dev, wnd, &sd, nullptr, nullptr, &sc) : E_FAIL;
        bool ok = false;
        if (SUCCEEDED(hr)) {
            void** table = *reinterpret_cast<void***>(sc.p);
            ok = PatchEntry(table, 8, reinterpret_cast<void*>(&HookPresent), reinterpret_cast<void**>(&g_origPresent)) &&
                 PatchEntry(table, 22, reinterpret_cast<void*>(&HookPresent1), reinterpret_cast<void**>(&g_origPresent1));
            if (ok && CComQIPtr<IDXGISwapChain3>(sc)) {
                // the colour space a renderer sets (HDR output); the table is long enough when it has IDXGISwapChain3
                PatchEntry(table, 38, reinterpret_cast<void*>(&HookSetColorSpace1), reinterpret_cast<void**>(&g_origSetColorSpace1));
            }
            Log("hook: %s (swap chain table %p)", ok ? "installed" : "can't patch", table);
        } else {
            Log("hook: can't create the probe swap chain (0x%08x)", hr);
        }
        sc.Release();
        if (wnd) {
            DestroyWindow(wnd);
        }
        return ok;
    }
}

bool CTvLaserGuard::Enabled()
{
    return CTvMode::GetValue(_T("LaserGuard"), 0) != 0;
}

void CTvLaserGuard::OnMediaLoaded(CMainFrame* pMainFrame)
{
    if (!pMainFrame || !Enabled()) {
        return;
    }
    const int delayMs = std::clamp(CTvMode::GetValue(_T("LaserLookAheadMs"), 100), 0, 400);
    g_delayMs = delayMs;
    // LaserMode: 0 = measure only, 1 = guard for DBLE High, 2 = for DBLE Low
    g_mode = std::clamp(CTvMode::GetValue(_T("LaserMode"), 1), 0, 2) - 1;
    g_view = std::clamp(CTvMode::GetValue(_T("LaserView"), 0), 0, 2);
    g_root = ::GetAncestor(pMainFrame->GetSafeHwnd(), GA_ROOT);
    if (!g_hookTried) {
        g_hookTried = true;
        g_hooked = InstallHook();
    }
    g_flush = true;
    g_active = g_hooked;
    // the picture comes delayMs later: the sound too, on top of the audio delay already set
    g_audioApplied = 0;
    if (g_hooked && delayMs > 0) {
        if (CComQIPtr<IAudioSwitcherFilter> pASF = FindFilter(__uuidof(CAudioSwitcherFilter), pMainFrame->m_pGB)) {
            const REFERENCE_TIME current = pASF->GetAudioTimeShift();
            g_audioApplied = static_cast<REFERENCE_TIME>(delayMs) * 10000;
            pASF->SetAudioTimeShift(current + g_audioApplied);
            Log("audio: delayed by %d ms more (now %lld ms)", delayMs, (current + g_audioApplied) / 10000);
        } else {
            Log("audio: no audio switcher in the graph: sound NOT delayed to match");
        }
    }
    Log("file opened: look-ahead %d ms, %s, hook %s", delayMs, g_mode >= 0 ? (g_mode == 0 ? "guard for DBLE High" : "guard for DBLE Low") : "measure only",
        g_hooked ? "on" : "off");
}

void CTvLaserGuard::OnCloseMedia()
{
    if (!g_active) {
        return;
    }
    g_active = false;
    std::lock_guard<std::mutex> lock(g_lock);
    ResetState(); // the renderer's device goes away with the graph
    g_audioApplied = 0;
    Log("file closed");
}

void CTvLaserGuard::Flush()
{
    if (g_active) {
        g_flush = true;
    }
}

void CTvLaserGuard::Refresh(CMainFrame* pMainFrame)
{
    if (!pMainFrame) {
        return;
    }
    // take back what was added to the sound, then apply the settings as on opening a file
    if (g_audioApplied != 0) {
        if (CComQIPtr<IAudioSwitcherFilter> pASF = FindFilter(__uuidof(CAudioSwitcherFilter), pMainFrame->m_pGB)) {
            pASF->SetAudioTimeShift(pASF->GetAudioTimeShift() - g_audioApplied);
        }
        g_audioApplied = 0;
    }
    {
        std::lock_guard<std::mutex> lock(g_lock);
        g_s.ringTried = -1; // size the buffer again for the new look-ahead
        g_s.ringInterval = 0.0;
    }
    if (!Enabled()) {
        g_active = false;
        std::lock_guard<std::mutex> lock(g_lock);
        ResetState();
        Log("turned off");
        return;
    }
    if (pMainFrame->GetLoadState() == MLS::LOADED) {
        OnMediaLoaded(pMainFrame);
    }
}
