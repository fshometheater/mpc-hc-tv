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
#include "TvThumbs.h"
#include "FGFilterLAV.h"
#include "PathUtils.h"
#include "DSUtil.h"
#include "moreuuids.h"
#include "BaseClasses/streams.h"
#include "LAVFilters/src/include/LAVSplitterSettings.h"
#include "LAVFilters/src/include/LAVVideoSettings.h"
#include "LAVFilters/src/include/IKeyFrameInfo.h"
#include <dvdmedia.h>
#include <dxva.h>
#include <dxva2api.h>
#include <emmintrin.h>
#include <process.h>
#include <atomic>
#include <cmath>
#include <thread>
#include <mvrInterfaces.h>
#include <initguid.h>
#include "LAVFilters/src/include/IMediaSideData.h"

bool PathIsOnOpticalDisc(CString path); // MainFrm.cpp

// Keep this file ASCII-only (see TvMenu.cpp).

namespace
{
    constexpr DWORD kIdleMs = 60000;       // the file is closed this long after the last picture was asked for (it takes some 300 MB for a 4K film)
    constexpr DWORD kIdleGpuMs = 3000;     // ... with the graphics card decoding: its memory is the film's again
    // While the place keeps moving (Effort::smooth): no more than one picture in this time, and in this many times what one takes
    constexpr struct { ULONGLONG ms; int times; } kPace[] = { { 200, 4 }, { 60, 2 }, { 0, 0 } };
    constexpr DWORD kFrameMs = 6000;       // longest wait for one picture
    constexpr DWORD kRestMs = 120;         // the place has to rest this long before the frames up to it are decoded
    constexpr REFERENCE_TIME kNear = 20000; // 2 ms: times are rounded differently
    constexpr ULONGLONG kLookMs = 1500;    // madVR's tone mapping follows the scene: looked at again after this
    constexpr float kGamma = 2.2f;
#ifdef _WIN64
    constexpr size_t kCacheBytes = 64u << 20;
#else
    constexpr size_t kCacheBytes = 16u << 20;
#endif

    // {16CE08C2-9E0F-4E3C-8F0B-5D33B0C3B6A7}
    const CLSID CLSID_TvThumbSink = { 0x16ce08c2, 0x9e0f, 0x4e3c, { 0x8f, 0x0b, 0x5d, 0x33, 0xb0, 0xc3, 0xb6, 0xa7 } };

    float PqToNits(float v)
    {
        const float p = std::pow(std::clamp(v, 0.0f, 1.0f), 1.0f / 78.84375f);
        return 10000.0f * std::pow(std::max(0.0f, p - 0.8359375f) / (18.8515625f - 18.6875f * p), 1.0f / 0.1593017578125f);
    }

    float NitsToPq(float nits)
    {
        const float y = std::pow(std::clamp(nits / 10000.0f, 0.0f, 1.0f), 0.1593017578125f);
        return std::pow((0.8359375f + 18.8515625f * y) / (1.0f + 18.6875f * y), 78.84375f);
    }

    // A smooth function of a positive number, from a table: 64 steps for each doubling, straight lines between them
    class Table
    {
    public:
        template <typename Function>
        explicit Table(const Function& f)
        {
            for (int i = 0; i < kCount; i++) {
                const int bits = kFirst + (i << kShift);
                float x;
                memcpy(&x, &bits, sizeof(x));
                m_v[i] = f(x);
            }
        }
        float operator()(float x) const
        {
            int bits;
            memcpy(&bits, &x, sizeof(bits));
            bits -= kFirst;
            if (bits <= 0) { // (negative ones too)
                return m_v[0];
            }
            const int i = bits >> kShift;
            return i >= kCount - 1 ? m_v[kCount - 1] : m_v[i] + (m_v[i + 1] - m_v[i]) * ((bits & ((1 << kShift) - 1)) * (1.0f / (1 << kShift)));
        }

    private:
        static constexpr int kShift = 23 - 6, kFirst = (127 - 20) << 23, kCount = 34 * 64 + 1; // 2^-20 to 2^14
        float m_v[kCount];
    };

    using Matrix = std::array<float, 9>;

    Matrix Multiply(const Matrix& a, const Matrix& b)
    {
        Matrix m;
        for (int r = 0; r < 3; r++) {
            for (int c = 0; c < 3; c++) {
                m[r * 3 + c] = a[r * 3] * b[c] + a[r * 3 + 1] * b[3 + c] + a[r * 3 + 2] * b[6 + c];
            }
        }
        return m;
    }

    Matrix Invert(const Matrix& m)
    {
        const float a = m[4] * m[8] - m[5] * m[7], b = m[5] * m[6] - m[3] * m[8], c = m[3] * m[7] - m[4] * m[6];
        const float det = m[0] * a + m[1] * b + m[2] * c;
        return { a / det, (m[2] * m[7] - m[1] * m[8]) / det, (m[1] * m[5] - m[2] * m[4]) / det,
                 b / det, (m[0] * m[8] - m[2] * m[6]) / det, (m[2] * m[3] - m[0] * m[5]) / det,
                 c / det, (m[1] * m[6] - m[0] * m[7]) / det, (m[0] * m[4] - m[1] * m[3]) / det };
    }

    // Linear RGB of these primaries (white D65) to XYZ
    Matrix ToXyz(const float (&p)[6])
    {
        Matrix m;
        for (int i = 0; i < 3; i++) {
            m[i] = p[i * 2] / p[i * 2 + 1];
            m[3 + i] = 1.0f;
            m[6 + i] = (1.0f - p[i * 2] - p[i * 2 + 1]) / p[i * 2 + 1];
        }
        const Matrix inv = Invert(m);
        constexpr float white[3] = { 0.3127f / 0.3290f, 1.0f, (1.0f - 0.3127f - 0.3290f) / 0.3290f };
        for (int i = 0; i < 3; i++) {
            const float s = inv[i * 3] * white[0] + inv[i * 3 + 1] * white[1] + inv[i * 3 + 2] * white[2];
            for (int r = 0; r < 3; r++) {
                m[r * 3 + i] *= s;
            }
        }
        return m;
    }

    constexpr float kBt709[6] = { 0.640f, 0.330f, 0.300f, 0.600f, 0.150f, 0.060f };
    constexpr float kBt2020[6] = { 0.708f, 0.292f, 0.170f, 0.797f, 0.131f, 0.046f };
    constexpr float kSmpteC[6] = { 0.630f, 0.340f, 0.310f, 0.595f, 0.155f, 0.070f };
    constexpr float kEbu[6] = { 0.640f, 0.330f, 0.290f, 0.600f, 0.150f, 0.060f };
    constexpr float kP3[6] = { 0.680f, 0.320f, 0.265f, 0.690f, 0.150f, 0.060f };

    // The names as in madVR's settings; not known: BT.709
    Matrix ToGamut(const float (&from)[6], const CStringW& gamut)
    {
        const auto& to = gamut == L"BT.2020" ? kBt2020 : gamut == L"DCI-P3" ? kP3 : gamut == L"BT.601" ? kSmpteC : gamut == L"PAL" ? kEbu : kBt709;
        return Multiply(Invert(ToXyz(to)), ToXyz(from));
    }

    // HDR down to SDR without madVR (and where it hasn't shown yet what it does): 1000 cd/m2 becomes white
    float PlainToneMap(float nits)
    {
        const float x = nits / 80.0f;
        constexpr float kWhite = 1000.0f / 80.0f;
        return std::min(1.0f, x * (1.0f + x / (kWhite * kWhite)) / (1.0f + x));
    }

    // One frame of madVR, as it is shown now, at a quarter of the size: the brightest channel of each pixel
    bool Grab(IMadVRFrameGrabber* grabber, DWORD flags, std::vector<BYTE>& out)
    {
        LPVOID dib = nullptr;
        if (FAILED(grabber->GrabFrame(ZOOM_25_PERCENT, flags | FLAGS_NO_SUBTITLES | FLAGS_NO_CUSTOM_SHADERS, CHROMA_UPSCALING_BILINEAR,
                                      IMAGE_DOWNSCALING_BILINEAR, IMAGE_UPSCALING_BILINEAR, 0, &dib, nullptr)) || !dib) {
            return false;
        }
        const auto* bih = static_cast<const BITMAPINFOHEADER*>(dib);
        const int w = bih->biWidth, h = std::abs(bih->biHeight), bytes = bih->biBitCount / 8, stride = (w * bytes + 3) & ~3;
        out.clear();
        if (bytes >= 3 && w > 0 && h > 0) {
            out.reserve(static_cast<size_t>(w) * h);
            for (int y = 0; y < h; y++) {
                const BYTE* p = static_cast<const BYTE*>(dib) + bih->biSize + static_cast<size_t>(y) * stride;
                for (int x = 0; x < w; x++, p += bytes) {
                    out.push_back(std::max({ p[0], p[1], p[2] }));
                }
            }
        }
        LocalFree(dib);
        return !out.empty();
    }

    // Adds what the film's current frame shows of madVR's processing. changed: it is noticeably another look now. False:
    // nothing learned, the film went on to another picture in the meantime (a cut, a jump)
    bool LearnLook(IUnknown* madVr, CTvThumbs::Look& look, bool& changed)
    {
        changed = false;
        CComQIPtr<IMadVRFrameGrabber> grabber = madVr;
        std::vector<BYTE> before, after, again;
        if (!grabber || !Grab(grabber, FLAGS_NO_HDR_SDR_CONVERSION, before) || !Grab(grabber, FLAGS_APPLY_CALIBRATION, after) ||
                !Grab(grabber, FLAGS_NO_HDR_SDR_CONVERSION, again) || before.size() != after.size() || before.size() != again.size()) {
            return false;
        }
        UINT64 moved = 0;
        for (size_t i = 0; i < before.size(); i++) {
            moved += std::abs(before[i] - again[i]);
        }
        if (moved > before.size() * 4) {
            return false; // on average more than 4 of 255
        }
        static const std::vector<float> light = [] { std::vector<float> t(256); for (int i = 0; i < 256; i++) { t[i] = std::pow(i / 255.0f, kGamma); } return t; }();
        float sum[256] = {};
        int count[256] = {};
        for (size_t i = 0; i < before.size(); i++) {
            sum[before[i]] += light[after[i]];
            count[before[i]]++;
        }
        // brighter before is brighter after: where a few pixels (edges) say otherwise, their neighbors' average by the numbers
        struct Block { double sum, count; int first, last; };
        std::vector<Block> blocks;
        for (int c = 8; c < 256; c++) {
            if (count[c] < 16) {
                continue;
            }
            // (pixels that moved a little are in there too)
            blocks.push_back({ sum[c], static_cast<double>(count[c]), c, c });
            while (blocks.size() > 1 && blocks[blocks.size() - 2].sum / blocks[blocks.size() - 2].count > blocks.back().sum / blocks.back().count) {
                const Block b = blocks.back();
                blocks.pop_back();
                blocks.back().sum += b.sum;
                blocks.back().count += b.count;
                blocks.back().last = b.last;
            }
        }
        if (blocks.empty() || (blocks.back().last >= 100 && blocks.back().sum / blocks.back().count < 1e-3)) {
            return true; // bright before and black after: not what is on the screen (madVR has no such picture with HDR output)
        }
        float change = 0.0f;
        int seen = 0;
        bool news = false;
        for (const Block& b : blocks) {
            for (int c = b.first; c <= b.last; c++) {
                if (count[c] < 16) {
                    continue;
                }
                const float y = std::max(1e-5f, static_cast<float>(b.sum / b.count));
                if (look[c] > 0.0f) {
                    change += std::fabs(std::log(y / look[c]));
                    seen++;
                } else {
                    news = true;
                }
                look[c] = y;
            }
        }
        changed = (seen == 0 && news) || (seen > 0 && change / seen > 0.12f);
        return true;
    }

    // The whole curve: the values not seen follow the plain conversion, moved to fit their neighbors
    CTvThumbs::Look WholeCurve(const CTvThumbs::Look& look, bool hdr)
    {
        CTvThumbs::Look plain, whole;
        for (int c = 0; c < 256; c++) {
            plain[c] = hdr ? PlainToneMap(PqToNits(c / 255.0f)) : std::pow(c / 255.0f, kGamma);
        }
        int last = -1;
        for (int c = 0; c <= 256; c++) {
            if (c < 256 && !(look[c] > 0.0f)) {
                continue;
            }
            if (c == 256 && last < 0) {
                return plain;
            }
            const float a = last >= 0 ? look[last] / std::max(1e-6f, plain[last]) : look[c] / std::max(1e-6f, plain[c]);
            const float b = c < 256 ? look[c] / std::max(1e-6f, plain[c]) : a;
            for (int k = last + 1; k < std::min(256, c + 1); k++) {
                whole[k] = plain[k] * (last >= 0 && c < 256 ? a + (b - a) * (k - last) / (c - last) : c < 256 ? b : a);
            }
            last = c;
        }
        // brighter stays brighter, also where earlier scenes and this one meet
        CTvThumbs::Look up = whole, down = whole;
        for (int c = 1; c < 256; c++) {
            up[c] = std::max(up[c], up[c - 1]);
            down[255 - c] = std::min(down[255 - c], down[256 - c]);
        }
        for (int c = 0; c < 256; c++) {
            whole[c] = std::min(1.0f, (up[c] + down[c]) / 2.0f);
        }
        return whole;
    }

    float HlgToNits(float v)
    {
        const float x = std::clamp(v, 0.0f, 1.0f);
        const float scene = x <= 0.5f ? x * x / 3.0f : (std::exp((x - 0.55991073f) / 0.17883277f) + 0.28466892f) / 12.0f;
        return 1000.0f * std::pow(scene, 1.2f);
    }

    // The sample's format: what's needed to turn it into a picture
    struct Format {
        int stride = 0;   // bytes
        int lines = 0;    // of the luma plane
        RECT crop = {};
        int arx = 0, ary = 0;
        bool deep = false; // P010 instead of NV12
        DWORD color = 0;   // DXVA_ExtendedFormat, 0 = not said

        bool Read(const AM_MEDIA_TYPE& mt)
        {
            if (mt.subtype != MEDIASUBTYPE_NV12 && mt.subtype != MEDIASUBTYPE_P010) {
                return false;
            }
            const BITMAPINFOHEADER* bih = nullptr;
            RECT source = {};
            if (mt.formattype == FORMAT_VideoInfo2 && mt.cbFormat >= sizeof(VIDEOINFOHEADER2)) {
                const auto* vih = reinterpret_cast<const VIDEOINFOHEADER2*>(mt.pbFormat);
                bih = &vih->bmiHeader;
                source = vih->rcSource;
                arx = static_cast<int>(vih->dwPictAspectRatioX);
                ary = static_cast<int>(vih->dwPictAspectRatioY);
                color = (vih->dwControlFlags & AMCONTROL_COLORINFO_PRESENT) ? vih->dwControlFlags : 0;
            } else if (mt.formattype == FORMAT_VideoInfo && mt.cbFormat >= sizeof(VIDEOINFOHEADER)) {
                const auto* vih = reinterpret_cast<const VIDEOINFOHEADER*>(mt.pbFormat);
                bih = &vih->bmiHeader;
                source = vih->rcSource;
                arx = ary = 0;
                color = 0;
            } else {
                return false;
            }
            deep = mt.subtype == MEDIASUBTYPE_P010;
            stride = bih->biWidth * (deep ? 2 : 1);
            lines = std::abs(bih->biHeight);
            const RECT all = { 0, 0, bih->biWidth, lines };
            if (IsRectEmpty(&source) || !IntersectRect(&crop, &source, &all)) {
                crop = all;
            }
            if (arx <= 0 || ary <= 0) {
                arx = crop.right - crop.left;
                ary = crop.bottom - crop.top;
            }
            return stride > 0 && lines > 0 && crop.right - crop.left >= 8 && crop.bottom - crop.top >= 8;
        }
    };

    // Dolby Vision without an HDR10 / SDR base picture (profile 5): its own color space, reshaped per frame
    struct Dovi {
        const MediaSideDataDOVIMetadata* md = nullptr;

        explicit Dovi(IMediaSample* sample)
        {
            CComQIPtr<IMediaSideData> side = sample;
            const BYTE* data = nullptr;
            size_t size = 0;
            if (side && SUCCEEDED(side->GetSideData(IID_MediaSideDataDOVIMetadataV2, &data, &size)) && data &&
                    size >= offsetof(MediaSideDataDOVIMetadata, Extensions)) {
                const auto* m = reinterpret_cast<const MediaSideDataDOVIMetadata*>(data);
                if (m->Header.vdr_rpu_profile == 0 && m->Header.bl_video_full_range_flag && m->Header.bl_bit_depth >= 8 && m->Header.bl_bit_depth <= 16 &&
                        m->Header.coef_log2_denom <= 32) {
                    md = m;
                }
            }
        }

        // in: Y, Cb, Cr of 0..1 as coded; out: linear BT.2020 in cd/m2
        void Convert(const float (&in)[3], float (&rgb)[3]) const
        {
            const float scale = 1.0f / static_cast<float>(1ull << md->Header.coef_log2_denom);
            const float top = static_cast<float>((1 << md->Header.bl_bit_depth) - 1);
            float sig[3];
            for (int c = 0; c < 3; c++) {
                const auto& curve = md->Mapping.curves[c];
                const int pieces = std::clamp<int>(curve.num_pivots - 1, 0, LAV_DOVI_MAX_PIECES);
                if (pieces == 0) {
                    sig[c] = in[c];
                    continue;
                }
                const float s = std::clamp(in[c], curve.pivots[0] / top, curve.pivots[pieces] / top);
                int p = 0;
                while (p < pieces - 1 && s >= curve.pivots[p + 1] / top) {
                    p++;
                }
                float v = 0.0f;
                if (curve.mapping_idc[p] == 0) { // polynomial
                    v = (curve.poly_coef[p][2] * scale * s + curve.poly_coef[p][1] * scale) * s + curve.poly_coef[p][0] * scale;
                } else { // from all three
                    v = curve.mmr_constant[p] * scale;
                    float t[7] = { in[0], in[1], in[2], in[0] * in[1], in[0] * in[2], in[1] * in[2], in[0] * in[1] * in[2] };
                    float power[7] = { 1, 1, 1, 1, 1, 1, 1 };
                    for (int o = 0; o < std::min<int>(curve.mmr_order[p], 3); o++) {
                        for (int k = 0; k < 7; k++) {
                            power[k] *= t[k];
                            v += curve.mmr_coef[p][o][k] * scale * power[k];
                        }
                    }
                }
                sig[c] = std::clamp(v, 0.0f, 1.0f);
            }
            const auto& cm = md->ColorMetadata;
            float lin[3], lms[3];
            for (int r = 0; r < 3; r++) {
                float v = 0.0f;
                for (int k = 0; k < 3; k++) {
                    v += static_cast<float>(cm.ycc_to_rgb_matrix[r * 3 + k]) * (sig[k] - static_cast<float>(cm.ycc_to_rgb_offset[k]));
                }
                lin[r] = PqToNits(v);
            }
            for (int r = 0; r < 3; r++) {
                lms[r] = static_cast<float>(cm.rgb_to_lms_matrix[r * 3] * lin[0] + cm.rgb_to_lms_matrix[r * 3 + 1] * lin[1] + cm.rgb_to_lms_matrix[r * 3 + 2] * lin[2]);
            }
            rgb[0] = 3.06441879f * lms[0] - 2.16597676f * lms[1] + 0.10155818f * lms[2];
            rgb[1] = -0.65612108f * lms[0] + 1.78554118f * lms[1] - 0.12943749f * lms[2];
            rgb[2] = 0.01736321f * lms[0] - 0.04725154f * lms[1] + 1.03004253f * lms[2];
        }
    };

    // Adds a line of the frame to the sums of its columns
    void AddLine(UINT32* sum, const BYTE* line, int count, bool deep)
    {
        const __m128i zero = _mm_setzero_si128();
        int i = 0;
        for (; i + 8 <= count; i += 8) {
            const __m128i v = deep ? _mm_loadu_si128(reinterpret_cast<const __m128i*>(line + i * 2))
                                   : _mm_unpacklo_epi8(_mm_loadl_epi64(reinterpret_cast<const __m128i*>(line + i)), zero);
            __m128i* to = reinterpret_cast<__m128i*>(sum + i);
            _mm_storeu_si128(to, _mm_add_epi32(_mm_loadu_si128(to), _mm_unpacklo_epi16(v, zero)));
            _mm_storeu_si128(to + 1, _mm_add_epi32(_mm_loadu_si128(to + 1), _mm_unpackhi_epi16(v, zero)));
        }
        for (; i < count; i++) {
            sum[i] += deep ? reinterpret_cast<const WORD*>(line)[i] : line[i];
        }
    }

    // Shrinks the frame (averaging) and turns it into SDR RGB
    bool MakePicture(IMediaSample* sample, const Format& f, int width, int rotation, const CTvThumbs::Look& look, const CStringW& gamut, bool pqOut, CTvThumbs::Picture& out)
    {
        BYTE* data = nullptr;
        if (FAILED(sample->GetPointer(&data)) || !data || sample->GetActualDataLength() < f.stride * f.lines * 3 / 2) {
            return false;
        }
        const int cropW = f.crop.right - f.crop.left, cropH = f.crop.bottom - f.crop.top;
        const bool turned = rotation == 90 || rotation == 270;
        const int w = std::clamp(turned ? MulDiv(width, f.ary, f.arx) : width, 16, 2048) & ~1; // (width: as shown, after turning)
        const int h = std::clamp(MulDiv(w, f.ary, f.arx), 16, 2048) & ~1;

        const DXVA2_ExtendedFormat ef = [&] { DXVA2_ExtendedFormat e; e.value = f.color; return e; }();
        const UINT transfer = f.color ? ef.VideoTransferFunction : 0;
        const bool pq = transfer == 15 /* MFVideoTransFunc_2084 */, hlg = transfer == 16 /* HLG */ || transfer == 18;
        const bool full = f.color && ef.NominalRange == DXVA2_NominalRange_0_255;
        const UINT matrix = f.color ? ef.VideoTransferMatrix : 0;
        const bool wide = matrix == 4 /* BT.2020 */ || pq || hlg;
        const bool sd = matrix == DXVA2_VideoTransferMatrix_BT601 || (matrix == 0 && cropW < 1024 && cropH < 600);
        const float kr = wide ? 0.2627f : sd ? 0.299f : 0.2126f, kb = wide ? 0.0593f : sd ? 0.114f : 0.0722f, kg = 1.0f - kr - kb;
        const Dovi dovi(sample);

        // tables: the transfer functions are slow
        static const std::vector<float> pqTable = [] { std::vector<float> t(4096); for (int i = 0; i < 4096; i++) { t[i] = PqToNits(i / 4095.0f); } return t; }();
        static const std::vector<float> hlgTable = [] { std::vector<float> t(4096); for (int i = 0; i < 4096; i++) { t[i] = HlgToNits(i / 4095.0f); } return t; }();
        static const std::vector<float> sdrTable = [] { std::vector<float> t(4096); for (int i = 0; i < 4096; i++) { t[i] = std::pow(i / 4095.0f, kGamma); } return t; }();
        // (by the square root: enough steps for the dark parts)
        static const std::vector<BYTE> gamma = [] { std::vector<BYTE> t(4096); for (int i = 0; i < 4096; i++) { t[i] = static_cast<BYTE>(std::pow(i / 4095.0f, 2.0f / kGamma) * 255.0f + 0.5f); } return t; }();
        auto at = [](float v) { return static_cast<int>(std::clamp(v, 0.0f, 1.0f) * 4095.0f + 0.5f); };
        const bool hdr = pq || hlg || dovi.md;
        out.pq = pqOut;
        // 8 bits are few for PQ: spread the steps over neighboring pixels
        static constexpr BYTE kDither[16] = { 0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5 };
        const Matrix toDisplay = ToGamut(wide || dovi.md ? kBt2020 : kBt709, pqOut ? CStringW(L"BT.2020") : gamut);
        const CTvThumbs::Look curve = WholeCurve(look, hdr);

        const BYTE* luma = data;
        const BYTE* chroma = data + static_cast<size_t>(f.stride) * f.lines;
        // 10 bits are the upper bits of 16: 64 .. 940 there is 16 .. 235 of 8 bits, full range goes to 1023
        const bool wholeRange = full || dovi.md;
        const float unit = !f.deep ? 1.0f / 255.0f : wholeRange ? 1.0f / (1023.0f * 64.0f) : 1.0f / (255.0f * 256.0f);
        const float neutral = f.deep && wholeRange ? 512.0f / 1023.0f : 128.0f / 255.0f;
        static const Table toCode([](float v) { return std::pow(v, 1.0f / kGamma); }), toPq(NitsToPq);

        // Each pixel is the average of a block of the frame (every n-th pixel of large ones). The lines of a row of blocks
        // are added up first, column by column
        struct Span { int from, to, step; float share; };
        auto span = [](int from, int to) { const int step = std::max(1, (to - from) / 4); return Span { from, to, step, 1.0f / ((to - from + step - 1) / step) }; };
        std::vector<Span> lumaAt(w), chromaAt(w);
        for (int x = 0; x < w; x++) {
            const int x0 = f.crop.left + x * cropW / w, x1 = std::max(x0 + 1, static_cast<int>(f.crop.left) + (x + 1) * cropW / w);
            lumaAt[x] = span(x0, x1);
            chromaAt[x] = span(x0 / 2, std::max(x0 / 2 + 1, x1 / 2));
        }
        std::vector<UINT32> lumaSum(f.crop.right), chromaSum(f.crop.right + 2);
        auto addUp = [&](std::vector<UINT32>& sums, const BYTE* plane, const Span& lines) {
            std::fill(sums.begin(), sums.end(), 0);
            for (int y = lines.from; y < lines.to; y += lines.step) {
                AddLine(sums.data(), plane + static_cast<size_t>(y) * f.stride, std::min<int>(static_cast<int>(sums.size()), f.stride / (f.deep ? 2 : 1)), f.deep);
            }
        };

        out.w = turned ? h : w;
        out.h = turned ? w : h;
        out.px.assign(static_cast<size_t>(w) * h, 0);
        for (int y = 0; y < h; y++) {
            const int y0 = f.crop.top + y * cropH / h, y1 = std::max(y0 + 1, static_cast<int>(f.crop.top) + (y + 1) * cropH / h);
            const Span lumaLines = span(y0, y1), chromaLines = span(y0 / 2, std::max(y0 / 2 + 1, y1 / 2));
            addUp(lumaSum, luma, lumaLines);
            addUp(chromaSum, chroma, chromaLines);
            const float lumaUnit = unit * lumaLines.share, chromaUnit = unit * chromaLines.share;
            for (int x = 0; x < w; x++) {
                UINT32 sum[3] = {};
                for (int i = lumaAt[x].from; i < lumaAt[x].to; i += lumaAt[x].step) {
                    sum[0] += lumaSum[i];
                }
                for (int i = chromaAt[x].from; i < chromaAt[x].to; i += chromaAt[x].step) {
                    sum[1] += chromaSum[i * 2];
                    sum[2] += chromaSum[i * 2 + 1];
                }
                const float raw[3] = { sum[0] * lumaUnit * lumaAt[x].share, sum[1] * chromaUnit * chromaAt[x].share, sum[2] * chromaUnit * chromaAt[x].share };
                float rgb[3];
                if (dovi.md) {
                    dovi.Convert(raw, rgb);
                } else {
                    const float Y = full ? raw[0] : (raw[0] - 16.0f / 255.0f) * 255.0f / 219.0f;
                    const float cb = (raw[1] - neutral) * (full ? 1.0f : 255.0f / 224.0f), cr = (raw[2] - neutral) * (full ? 1.0f : 255.0f / 224.0f);
                    rgb[0] = Y + 2.0f * (1.0f - kr) * cr;
                    rgb[2] = Y + 2.0f * (1.0f - kb) * cb;
                    rgb[1] = (Y - kr * rgb[0] - kb * rgb[2]) / kg;
                    for (float& c : rgb) {
                        c = (pq ? pqTable : hlg ? hlgTable : sdrTable)[at(c)];
                    }
                }
                BYTE px[3];
                if (out.pq) { // as madVR sends the film itself
                    if (!hdr) { // SDR in an HDR signal: white at 200 cd/m2
                        const float bt709[3] = { rgb[0] * 200.0f, rgb[1] * 200.0f, rgb[2] * 200.0f };
                        for (int c = 0; c < 3; c++) {
                            rgb[c] = toDisplay[c * 3] * bt709[0] + toDisplay[c * 3 + 1] * bt709[1] + toDisplay[c * 3 + 2] * bt709[2];
                        }
                    }
                    const float dither = (kDither[(y & 3) * 4 + (x & 3)] + 0.5f) / 16.0f;
                    for (int c = 0; c < 3; c++) {
                        px[c] = static_cast<BYTE>(std::min(255.0f, toPq(rgb[c]) * 255.0f + dither));
                    }
                } else {
                    // the display's colors, then the brightness by the brightest part (keeps the hue)
                    float to[3];
                    for (int c = 0; c < 3; c++) {
                        to[c] = std::max(0.0f, toDisplay[c * 3] * rgb[0] + toDisplay[c * 3 + 1] * rgb[1] + toDisplay[c * 3 + 2] * rgb[2]);
                    }
                    const float peak = std::max(1e-6f, std::max(to[0], std::max(to[1], to[2])));
                    const float code = std::min(255.0f, (hdr ? toPq : toCode)(peak) * 255.0f);
                    const int c0 = static_cast<int>(code), c1 = std::min(255, c0 + 1);
                    const float k = (curve[c0] + (curve[c1] - curve[c0]) * (code - c0)) / peak;
                    for (int c = 0; c < 3; c++) {
                        px[c] = gamma[at(std::sqrt(std::min(1.0f, to[c] * k)))];
                    }
                }
                size_t to = static_cast<size_t>(y) * w + x;
                if (rotation == 180) {
                    to = static_cast<size_t>(h - 1 - y) * w + (w - 1 - x);
                } else if (rotation == 90) { // clockwise
                    to = static_cast<size_t>(x) * h + (h - 1 - y);
                } else if (rotation == 270) {
                    to = static_cast<size_t>(w - 1 - x) * h + y;
                }
                out.px[to] = (px[0] << 16) | (px[1] << 8) | px[2];
            }
        }
        return true;
    }

    // The end of the chain: takes the first frame after each seek, then lets the decoder rest
    class CThumbSink : public CBaseRenderer
    {
    public:
        CThumbSink(HRESULT* phr)
            : CBaseRenderer(CLSID_TvThumbSink, NAME("TV thumbnails"), nullptr, phr)
            , m_evDone(TRUE) {
        }

        CAMEvent m_evDone;            // a frame, or the end of the file without one: for the seek m_nDone says
        std::atomic<int> m_nWidth = 0;
        std::atomic<int> m_nRotation = 0;
        void SetLook(const CTvThumbs::Look& look, const CStringW& gamut, bool pq)
        {
            CAutoLock lock(&m_csPicture);
            m_look = look;
            m_gamut = gamut;
            m_bPq = pq;
        }
        // Every seek has a number (flushes so far). What belongs to an earlier one can still arrive while the next is
        // asked for, above all the end of the stream after its frame: that isn't an answer to it
        int Seeks() const { return m_nSeek; }
        bool IsDone(int seek)
        {
            CAutoLock lock(&m_csPicture);
            if (m_nDone >= seek) {
                return true;
            }
            m_evDone.Reset();
            return false;
        }
        std::shared_ptr<CTvThumbs::Picture> Take() // at: its time
        {
            CAutoLock lock(&m_csPicture);
            return std::move(m_picture);
        }

        HRESULT CheckMediaType(const CMediaType* pmt) override
        {
            Format f;
            return pmt->majortype == MEDIATYPE_Video && f.Read(*pmt) ? S_OK : VFW_E_TYPE_NOT_ACCEPTED;
        }
        HRESULT SetMediaType(const CMediaType* pmt) override
        {
            CAutoLock lock(&m_csPicture);
            m_format = Format();
            return m_format.Read(*pmt) ? S_OK : VFW_E_TYPE_NOT_ACCEPTED;
        }
        HRESULT DoRenderSample(IMediaSample*) override { return S_OK; }

        HRESULT EndFlush() override // a seek: the next frame counts
        {
            const HRESULT hr = __super::EndFlush();
            CAutoLock lock(&m_csPicture);
            m_picture.reset();
            m_nSeek++;
            m_bArmed = true;
            return hr;
        }
        HRESULT Receive(IMediaSample* sample) override
        {
            const HRESULT hr = m_pInputPin->CBaseInputPin::Receive(sample); // flushing, stopped, a new format
            if (hr != S_OK) {
                return hr;
            }
            if (!m_bArmed.exchange(false)) {
                return S_FALSE;
            }
            CAutoLock lock(&m_csPicture);
            AM_MEDIA_TYPE* mt = nullptr;
            if (sample->GetMediaType(&mt) == S_OK && mt) {
                m_format = Format();
                m_format.Read(*mt);
                DeleteMediaType(mt);
            }
            auto picture = std::make_shared<CTvThumbs::Picture>();
            if (m_format.stride > 0 && MakePicture(sample, m_format, m_nWidth, m_nRotation, m_look, m_gamut, m_bPq, *picture)) {
                REFERENCE_TIME start = 0, stop = 0;
                picture->at = m_pInputPin->CurrentStartTime() + (SUCCEEDED(sample->GetTime(&start, &stop)) ? start : 0);
                m_picture = std::move(picture);
                Done();
            } // (else the end of the stream says so)
            Ready(); // paused
            return S_FALSE; // enough: no more until the next seek
        }
        HRESULT EndOfStream() override
        {
            CAutoLock lock(&m_csPicture);
            Done();
            return S_OK;
        }

    private:
        void Done()
        {
            m_nDone = m_nSeek;
            m_evDone.Set();
        }

        std::atomic<int> m_nSeek = 0;
        int m_nDone = -1;
        CCritSec m_csPicture;
        CTvThumbs::Look m_look = {};
        CStringW m_gamut;
        bool m_bPq = false;
        Format m_format;
        std::shared_ptr<CTvThumbs::Picture> m_picture;
        std::atomic<bool> m_bArmed = true;
    };

    // Between splitter and decoder: holds one key frame back and stops the splitter there (it would read ahead at full
    // speed while that is decoded). The reader's thread hands it to the decoder (Decode) and ends the stream after it, so that there is
    // exactly one frame to do, and it comes out at once. Its time is moved into the segment (the splitter starts at the
    // key frame before the asked place; LAV Video drops what is before the segment)
    class CKeyFrameGate : public CBaseFilter, public CCritSec
    {
        class CIn : public CBaseInputPin
        {
        public:
            CIn(CKeyFrameGate* gate, HRESULT* phr) : CBaseInputPin(NAME("In"), gate, gate, phr, L"In"), m_gate(gate) {}
            HRESULT CheckMediaType(const CMediaType* pmt) override { return pmt->majortype == MEDIATYPE_Video ? S_OK : VFW_E_TYPE_NOT_ACCEPTED; }
            STDMETHODIMP Receive(IMediaSample* sample) override
            {
                const HRESULT hr = __super::Receive(sample);
                return hr == S_OK ? m_gate->Pass(sample, CurrentStartTime()) : hr;
            }
            STDMETHODIMP BeginFlush() override
            {
                const HRESULT hr = __super::BeginFlush();
                m_gate->m_out.DeliverBeginFlush();
                return hr;
            }
            STDMETHODIMP EndFlush() override
            {
                m_gate->Reset();
                m_gate->m_out.DeliverEndFlush();
                return __super::EndFlush();
            }
            STDMETHODIMP NewSegment(REFERENCE_TIME start, REFERENCE_TIME stop, double rate) override
            {
                __super::NewSegment(start, stop, rate);
                return m_gate->m_out.DeliverNewSegment(start, stop, rate);
            }
            STDMETHODIMP EndOfStream() override
            {
                if (m_gate->m_bDone) {
                    return S_OK;
                }
                const HRESULT hr = m_gate->m_out.DeliverEndOfStream();
                m_gate->m_evStopped.Set();
                return hr;
            }
            IMemAllocator* Allocator() const { return m_pAllocator; }
            const CMediaType& Type() const { return m_mt; }
            bool ReadOnlySamples() const { return !!m_bReadOnly; }

        private:
            CKeyFrameGate* m_gate;
        };
        class COut : public CBaseOutputPin
        {
        public:
            COut(CKeyFrameGate* gate, HRESULT* phr) : CBaseOutputPin(NAME("Out"), gate, gate, phr, L"Out"), m_gate(gate) {}
            HRESULT CheckMediaType(const CMediaType* pmt) override { return m_gate->m_in.IsConnected() && *pmt == m_gate->m_in.Type() ? S_OK : VFW_E_TYPE_NOT_ACCEPTED; }
            HRESULT GetMediaType(int i, CMediaType* pmt) override
            {
                if (i != 0 || !m_gate->m_in.IsConnected()) {
                    return VFW_S_NO_MORE_ITEMS;
                }
                return pmt->Set(m_gate->m_in.Type());
            }
            // the splitter's samples go on as they are
            HRESULT DecideAllocator(IMemInputPin* pin, IMemAllocator** alloc) override
            {
                *alloc = m_gate->m_in.Allocator();
                if (!*alloc) {
                    return VFW_E_NO_ALLOCATOR;
                }
                (*alloc)->AddRef();
                return pin->NotifyAllocator(*alloc, m_gate->m_in.ReadOnlySamples());
            }
            HRESULT DecideBufferSize(IMemAllocator*, ALLOCATOR_PROPERTIES*) override { return E_UNEXPECTED; }

        private:
            CKeyFrameGate* m_gate;
        };

    public:
        CKeyFrameGate(HRESULT* phr)
            : CBaseFilter(NAME("TV key frames"), nullptr, this, CLSID_TvThumbSink), m_evStopped(TRUE), m_in(this, phr), m_out(this, phr) {
        }
        int GetPinCount() override { return 2; }
        CBasePin* GetPin(int n) override { return n == 0 ? static_cast<CBasePin*>(&m_in) : n == 1 ? &m_out : nullptr; }

        std::atomic<bool> m_bOnlyOne = true;        // off: all frames from the key frame on, for streams whose key frame alone gives no picture
        std::atomic<bool> m_bToPlace = false;       // the frames from the key frame up to the asked place (the decoder shows the first one there)
        std::atomic<REFERENCE_TIME> m_rtKeyFrame = 0; // the time of the one it stopped at
        CAMEvent m_evStopped;                       // it holds a key frame, or the file ended without one

        bool HasKeyFrame()
        {
            CAutoLock lock(&m_csKey);
            return m_key != nullptr;
        }
        void Decode()
        {
            CComPtr<IMediaSample> key;
            {
                CAutoLock lock(&m_csKey);
                key.Attach(m_key.Detach());
            }
            if (key) {
                m_out.Deliver(key);
                m_out.DeliverEndOfStream(); // (also when it didn't like it: the sink has its answer then)
            }
        }
        // Nothing more from this place: the splitter stops reading, and what was held back goes
        void Enough()
        {
            m_bDone = true;
            CAutoLock lock(&m_csKey);
            m_key.Release();
        }

    private:
        // H.264, H.265: a frame that no other one is made from. Before the place it needs no decoding (often two of three)
        bool NobodyNeeds(IMediaSample* sample)
        {
            const CMediaType& mt = m_in.Type();
            const bool avc = mt.subtype == MEDIASUBTYPE_AVC1 || mt.subtype == MEDIASUBTYPE_H264 || mt.subtype == MEDIASUBTYPE_h264;
            const bool hevc = mt.subtype == MEDIASUBTYPE_HEVC || mt.subtype == MEDIASUBTYPE_HVC1;
            BYTE* p = nullptr;
            const long size = sample->GetActualDataLength();
            if ((!avc && !hevc) || mt.formattype != FORMAT_MPEG2Video || mt.cbFormat < sizeof(MPEG2VIDEOINFO) - sizeof(DWORD) || size < 8 || FAILED(sample->GetPointer(&p)) || !p) {
                return false;
            }
            const bool startCodes = p[0] == 0 && p[1] == 0 && (p[2] == 1 || (p[2] == 0 && p[3] == 1));
            const long prefix = static_cast<long>(reinterpret_cast<const MPEG2VIDEOINFO*>(mt.pbFormat)->dwFlags); // bytes of each length
            if (!startCodes && (prefix < 1 || prefix > 4)) {
                return false;
            }
            for (long i = 0; i + 6 < size;) { // its parts: the first one with picture data says it
                if (startCodes) {
                    if (p[i] != 0 || p[i + 1] != 0 || p[i + 2] != 1) {
                        i++;
                        continue;
                    }
                    i += 3;
                }
                ULONGLONG length = 0;
                for (int k = 0; !startCodes && k < prefix; k++) {
                    length = length << 8 | p[i++];
                }
                if (i + 1 >= size) {
                    return false;
                }
                if (avc) {
                    if (const int type = p[i] & 31; type >= 1 && type <= 5) {
                        return (p[i] & 0x60) == 0;
                    }
                } else if (const int type = p[i] >> 1 & 63; type < 32) {
                    const int layer = p[i + 1] & 7;
                    m_nLayer = std::max(m_nLayer, layer);
                    return type < 16 && type % 2 == 0 && layer >= m_nLayer; // (a higher layer can still be made from it)
                }
                if (!startCodes) {
                    if (length > static_cast<ULONGLONG>(size - i)) {
                        return false;
                    }
                    i += static_cast<long>(length);
                }
            }
            return false;
        }

        // (an error: at S_FALSE LAV Splitter first flushes and tries once more)
        static constexpr HRESULT kStopReading = VFW_E_WRONG_STATE;

        void Reset()
        {
            CAutoLock lock(&m_csKey);
            m_key.Release();
            m_bStarted = m_bDone = false;
            m_nSkipped = 0;
            m_evStopped.Reset();
        }
        HRESULT Pass(IMediaSample* sample, REFERENCE_TIME segment)
        {
            if (m_bDone) {
                return kStopReading;
            }
            REFERENCE_TIME start = 0, stop = 0;
            const HRESULT timed = sample->GetTime(&start, &stop);
            if (!m_bStarted) {
                if (sample->IsSyncPoint() != S_OK && ++m_nSkipped < 500) {
                    return S_OK; // from the middle of a group of pictures
                }
                m_bStarted = true;
                m_rtShift = SUCCEEDED(timed) && start < 0 && !m_bToPlace ? -start : 0;
                m_rtKeyFrame = segment + (SUCCEEDED(timed) ? start : 0);
            }
            if (SUCCEEDED(timed)) {
                start += m_rtShift;
                stop += m_rtShift;
                sample->SetTime(&start, timed == S_OK ? &stop : nullptr);
            }
            if (m_bToPlace && timed == S_OK && start < 0 && NobodyNeeds(sample)) {
                return S_OK;
            }
            if (m_bOnlyOne && !m_bToPlace) {
                CAutoLock lock(&m_csKey);
                m_bDone = true;
                m_key = sample;
                m_evStopped.Set();
                return kStopReading;
            }
            const HRESULT hr = m_out.Deliver(sample);
            return hr == S_FALSE ? kStopReading : hr;
        }

        CIn m_in;
        COut m_out;
        std::atomic<bool> m_bStarted = false, m_bDone = false;
        int m_nSkipped = 0;
        int m_nLayer = 0; // H.265: the highest temporal layer seen
        REFERENCE_TIME m_rtShift = 0;
        CCritSec m_csKey;
        CComPtr<IMediaSample> m_key;
    };

    CComPtr<IPin> VideoOut(IBaseFilter* filter)
    {
        CComPtr<IEnumPins> pins;
        CComPtr<IPin> pin;
        if (filter && SUCCEEDED(filter->EnumPins(&pins))) {
            while (pins->Next(1, &pin, nullptr) == S_OK) {
                PIN_DIRECTION dir;
                CComPtr<IEnumMediaTypes> types;
                if (SUCCEEDED(pin->QueryDirection(&dir)) && dir == PINDIR_OUTPUT && SUCCEEDED(pin->EnumMediaTypes(&types))) {
                    AM_MEDIA_TYPE* mt = nullptr;
                    if (types->Next(1, &mt, nullptr) == S_OK && mt) {
                        const bool video = mt->majortype == MEDIATYPE_Video;
                        DeleteMediaType(mt);
                        if (video) {
                            return pin;
                        }
                    }
                }
                pin.Release();
            }
        }
        return nullptr;
    }

    CComPtr<IPin> FirstPin(IBaseFilter* filter, PIN_DIRECTION want)
    {
        CComPtr<IEnumPins> pins;
        CComPtr<IPin> pin;
        if (filter && SUCCEEDED(filter->EnumPins(&pins))) {
            while (pins->Next(1, &pin, nullptr) == S_OK) {
                PIN_DIRECTION dir;
                if (SUCCEEDED(pin->QueryDirection(&dir)) && dir == want) {
                    return pin;
                }
                pin.Release();
            }
        }
        return nullptr;
    }

    // The file, opened a second time
    struct Reader {
        CComPtr<IGraphBuilder> graph;
        CComPtr<IMediaControl> control;
        CComPtr<IMediaSeeking> seeking;
        CComPtr<IBaseFilter> gateRef, sinkRef;
        CKeyFrameGate* gate = nullptr;
        CThumbSink* sink = nullptr;
        std::vector<REFERENCE_TIME> keys; // the file's own list of key frames, if it has one

        ~Reader() { Close(); }

        bool Open(const CStringW& path, bool gpu)
        {
            CComPtr<IBaseFilter> source, decoder;
            if (FAILED(graph.CoCreateInstance(CLSID_FilterGraphNoThread)) ||
                    FAILED(LoadExternalFilter(CFGFilterLAV::GetFilterPath(CFGFilterLAV::SPLITTER_SOURCE), GUID_LAVSplitterSource, &source)) ||
                    FAILED(LoadExternalFilter(CFGFilterLAV::GetFilterPath(CFGFilterLAV::VIDEO_DECODER), GUID_LAVVideo, &decoder))) {
                return false;
            }
            // LAV's defaults, not what's set for LAV in Windows; nothing of this is saved
            if (CComQIPtr<ILAVFSettings> settings = source) {
                settings->SetRuntimeConfig(TRUE);
                settings->SetTrayIcon(FALSE);
                settings->SetMaxQueueSize(1); // it reads ahead until it is told to stop: only a little
            }
            CComQIPtr<ILAVVideoSettings> settings = decoder;
            if (!settings || FAILED(settings->SetRuntimeConfig(TRUE))) {
                return false;
            }
            settings->SetTrayIcon(FALSE);
            settings->SetHWAccel(gpu ? HWAccel_D3D11 : HWAccel_None); // (what the graphics card can't do, LAV does in software)
            settings->SetNumThreads(std::clamp<DWORD>(std::thread::hardware_concurrency() / 2, 1, 4)); // a key frame alone is as fast with one, the way from it to a place three times as fast
            for (int i = 0; i < LAVOutPixFmt_NB; i++) {
                settings->SetPixelFormat(static_cast<LAVOutPixFmts>(i), i == LAVOutPixFmt_NV12 || i == LAVOutPixFmt_P010);
            }

            HRESULT hr = S_OK;
            sink = DEBUG_NEW CThumbSink(&hr);
            sinkRef = sink;
            gate = DEBUG_NEW CKeyFrameGate(&hr);
            gateRef = gate;
            CComQIPtr<IFileSourceFilter> file = source;
            if (FAILED(hr) || !file || FAILED(graph->AddFilter(source, L"Source")) || FAILED(graph->AddFilter(decoder, L"Decoder")) ||
                    FAILED(graph->AddFilter(gateRef, L"Key frames")) || FAILED(graph->AddFilter(sinkRef, L"Thumbnails")) || FAILED(file->Load(path, nullptr))) {
                return false;
            }
            CComPtr<IPin> out = VideoOut(source), gateIn = FirstPin(gateRef, PINDIR_INPUT), gateOut = FirstPin(gateRef, PINDIR_OUTPUT), in = FirstPin(decoder, PINDIR_INPUT);
            if (!out || !in || !Connect(out, gateIn, gateOut, in)) {
                return false;
            }
            CComPtr<IPin> frames = FirstPin(decoder, PINDIR_OUTPUT), end = FirstPin(sinkRef, PINDIR_INPUT);
            if (!frames || !end || FAILED(graph->ConnectDirect(frames, end, nullptr))) {
                return false;
            }
            if (CComQIPtr<IMediaFilter> clock = graph) {
                clock->SetSyncSource(nullptr);
            }
            control = graph;
            seeking = source; // (the gate isn't asked: the splitter is told directly)
            // Matroska, MP4, AVI: it goes to the key frame itself, so the first packet is enough. (In others it is found on the way)
            UINT count = 0;
            if (CComQIPtr<IKeyFrameInfo> info = source; info && SUCCEEDED(info->GetKeyFrameCount(count))) {
                m_nReadAhead = 0;
                SetReadAhead(0);
            }
            return control && seeking;
        }

        // The last place that has the same key frame as rt, when that one is at from
        REFERENCE_TIME LastPlaceOf(REFERENCE_TIME from, REFERENCE_TIME rt)
        {
            if (!m_bKeysRead) { // (after the first jump: a Matroska file's list is read then)
                m_bKeysRead = true;
                UINT count = 0;
                CComQIPtr<IKeyFrameInfo> info = seeking; // Matroska, MP4, AVI
                if (info && SUCCEEDED(info->GetKeyFrameCount(count)) && count > 1) {
                    keys.resize(count);
                    keys.resize(SUCCEEDED(info->GetKeyFrames(&TIME_FORMAT_MEDIA_TIME, keys.data(), count)) ? std::min<size_t>(count, keys.size()) : 0);
                    std::sort(keys.begin(), keys.end());
                }
            }
            const auto next = std::upper_bound(keys.begin(), keys.end(), rt);
            return next != keys.begin() && next != keys.end() && std::abs(*(next - 1) - from) <= kNear ? std::max(rt, *next - 1) : rt;
        }

        // The key frame at or before rt. known: whether there is a picture of the one at this time already (then none is made)
        template <typename Known>
        std::shared_ptr<CTvThumbs::Picture> At(REFERENCE_TIME rt, int width, int rotation, HANDLE abort, const Known& known, REFERENCE_TIME& from)
        {
            sink->m_nWidth = width;
            sink->m_nRotation = rotation;
            if (gate->m_bToPlace.exchange(false)) {
                SetReadAhead(m_nReadAhead);
            }
            for (;;) {
                const int seek = sink->Seeks() + (m_bRunning ? 1 : 0); // (not running yet: nothing to flush)
                REFERENCE_TIME to = rt != m_rtLast ? rt : rt + 1; // the same place again would not be a seek
                m_rtLast = to;
                if (FAILED(seeking->SetPositions(&to, AM_SEEKING_AbsolutePositioning, nullptr, AM_SEEKING_NoPositioning))) {
                    return nullptr;
                }
                if (!m_bRunning) {
                    m_bRunning = SUCCEEDED(control->Pause());
                }
                const ULONGLONG until = GetTickCount64() + kFrameMs;
                if (gate->m_bOnlyOne) {
                    const HANDLE wait[] = { gate->m_evStopped, abort };
                    if (WaitForMultipleObjects(2, wait, FALSE, kFrameMs) != WAIT_OBJECT_0) {
                        gate->Enough();
                        return nullptr;
                    }
                    if (gate->HasKeyFrame()) {
                        from = std::max<REFERENCE_TIME>(0, gate->m_rtKeyFrame);
                        if (known(from)) {
                            gate->Enough();
                            return nullptr;
                        }
                        gate->Decode();
                    }
                }
                const HANDLE wait[] = { sink->m_evDone, abort };
                do {
                    const ULONGLONG now = GetTickCount64();
                    if (now >= until || WaitForMultipleObjects(2, wait, FALSE, static_cast<DWORD>(until - now)) != WAIT_OBJECT_0) {
                        gate->Enough();
                        return nullptr;
                    }
                } while (!sink->IsDone(seek));
                gate->Enough();
                if (auto picture = sink->Take()) {
                    from = picture->at = picture->from = std::max<REFERENCE_TIME>(0, gate->m_rtKeyFrame);
                    return picture;
                }
                if (!gate->m_bOnlyOne.exchange(false)) {
                    return nullptr; // the end of the file
                }
                SetReadAhead(m_nReadAhead = 1);
            }
        }

        // The frame the film shows after a jump to this place. Nothing if another one is wanted meanwhile (wake)
        std::shared_ptr<CTvThumbs::Picture> Exact(REFERENCE_TIME place, int width, int rotation, HANDLE abort, HANDLE wake)
        {
            sink->m_nWidth = width;
            sink->m_nRotation = rotation;
            if (!gate->m_bToPlace.exchange(true)) {
                SetReadAhead(1);
            }
            const int seek = sink->Seeks() + (m_bRunning ? 1 : 0);
            REFERENCE_TIME to = place != m_rtLast ? place : std::max<REFERENCE_TIME>(0, place - 1);
            m_rtLast = to;
            if (FAILED(seeking->SetPositions(&to, AM_SEEKING_AbsolutePositioning, nullptr, AM_SEEKING_NoPositioning))) {
                return nullptr;
            }
            if (!m_bRunning) {
                m_bRunning = SUCCEEDED(control->Pause());
            }
            const ULONGLONG until = GetTickCount64() + kFrameMs;
            const HANDLE wait[] = { sink->m_evDone, abort, wake };
            do {
                const ULONGLONG now = GetTickCount64();
                if (now >= until || WaitForMultipleObjects(3, wait, FALSE, static_cast<DWORD>(until - now)) != WAIT_OBJECT_0) {
                    gate->Enough();
                    return nullptr;
                }
            } while (!sink->IsDone(seek));
            gate->Enough();
            return sink->Take();
        }

        void Close()
        {
            if (gate) {
                gate->Enough();
            }
            if (control) {
                control->Stop();
            }
            seeking.Release();
            control.Release();
            graph.Release();
            gateRef.Release();
            sinkRef.Release();
            gate = nullptr;
            sink = nullptr;
        }

    private:
        void SetReadAhead(DWORD packets) // (of what waits for the decoder; 1 = up to 16 of them)
        {
            if (CComQIPtr<ILAVFSettings> settings = seeking) {
                settings->SetMaxQueueSize(packets);
            }
        }

        // The splitter can offer several types for one stream, and the gate would take any: the first one the decoder takes
        bool Connect(IPin* out, IPin* gateIn, IPin* gateOut, IPin* in)
        {
            CComPtr<IEnumMediaTypes> types;
            if (FAILED(out->EnumMediaTypes(&types))) {
                return false;
            }
            AM_MEDIA_TYPE* mt = nullptr;
            while (types->Next(1, &mt, nullptr) == S_OK && mt) {
                bool ok = false;
                if (in->QueryAccept(mt) == S_OK && SUCCEEDED(graph->ConnectDirect(out, gateIn, mt))) {
                    ok = SUCCEEDED(graph->ConnectDirect(gateOut, in, nullptr));
                    if (!ok) {
                        graph->Disconnect(out);
                        graph->Disconnect(gateIn);
                    }
                }
                DeleteMediaType(mt);
                mt = nullptr;
                if (ok) {
                    return true;
                }
            }
            return false;
        }

        DWORD m_nReadAhead = 1; // for the key frames alone
        bool m_bRunning = false;
        bool m_bKeysRead = false;
        REFERENCE_TIME m_rtLast = -1;
    };
}

CTvThumbs& CTvThumbs::Instance()
{
    static CTvThumbs* const instance = DEBUG_NEW CTvThumbs; // never deleted, see the destructor
    return *instance;
}

bool CTvThumbs::CanShow(const CStringW& path)
{
    if (path.IsEmpty() || _wcsicmp(PathFindExtensionW(path), L".avs") == 0) {
        return false;
    }
    CString url = path;
    if (PathUtils::IsURL(url)) {
        url.MakeLower();
        if (url.Left(7) != L"http://" && url.Left(8) != L"https://") {
            return false;
        }
        // a media server converts these while they play: a second reader would move the first one
        const bool converted = url.Find(L".m3u8") >= 0 || url.Find(L"transcod") >= 0 ||
                               (url.Find(L"/videos/") >= 0 && url.Find(L"/stream") >= 0 && url.Find(L"static=true") < 0);
        return !converted;
    }
    return !PathIsOnOpticalDisc(path);
}

const CTvThumbs::Picture* CTvThumbs::Find(REFERENCE_TIME rt) const
{
    for (const auto& p : m_cache) {
        if (!p->exact && rt >= p->from && rt <= p->to) {
            return p.get();
        }
    }
    return nullptr;
}

const CTvThumbs::Picture* CTvThumbs::FindExact(REFERENCE_TIME place) const
{
    for (const auto& p : m_cache) { // (an exact one that isn't right any more: to is before from)
        if (p->to >= p->from && std::abs((p->exact ? p->from : p->at) - place) <= kNear) {
            return p.get();
        }
    }
    return nullptr;
}

void CTvThumbs::Want(const CStringW& path, REFERENCE_TIME rt, REFERENCE_TIME place, int width, int rotation, const Display& display, const Effort& effort)
{
    std::lock_guard<std::mutex> lock(m_lock);
    if (path == m_failed && !path.IsEmpty()) {
        return;
    }
    if (path != m_path || width != m_nWidth || rotation != m_nRotation || display.gamut != m_display.gamut || display.pq != m_display.pq) {
        m_cache.clear();
    }
    if (!m_hThread) {
        m_hWake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        m_hAbort = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        m_hClosed = CreateEventW(nullptr, TRUE, TRUE, nullptr);
        m_hThread = reinterpret_cast<HANDLE>(_beginthreadex(nullptr, 0, ThreadProc, this, 0, nullptr));
        if (!m_hThread) {
            return;
        }
    }
    m_path = path;
    m_nWidth = width;
    m_nRotation = rotation;
    m_display = display;
    m_effort = effort;
    m_rtWant = rt;
    m_rtPlace = place;
    SetEvent(m_hWake);
}

std::shared_ptr<const CTvThumbs::Picture> CTvThumbs::Get(REFERENCE_TIME rt, REFERENCE_TIME place, const Picture* shown)
{
    std::lock_guard<std::mutex> lock(m_lock);
    const Picture* found = place >= 0 ? FindExact(place) : nullptr;
    if (!found) {
        found = Find(rt);
        if (found && place >= 0) { // on the way from place to place the picture doesn't go back to the key frame in between
            for (const auto& p : m_cache) {
                if ((p->to >= p->from || p.get() == shown) && p->at > found->at && p->at <= place) {
                    found = p.get();
                }
            }
        }
    }
    for (const auto& p : m_cache) {
        if (p.get() == (found ? found : shown)) {
            return p;
        }
    }
    return m_cache.empty() ? nullptr : m_cache.front(); // (nothing shown yet, or it made room for newer ones)
}

void CTvThumbs::Close(DWORD waitMs)
{
    {
        std::lock_guard<std::mutex> lock(m_lock);
        m_failed.Empty();
        m_cache.clear();
        if (!m_hThread || m_path.IsEmpty()) {
            return;
        }
        m_path.Empty();
        m_display = Display();
        m_rtWant = -1;
        SetEvent(m_hAbort);
        SetEvent(m_hWake);
    }
    WaitForSingleObject(m_hClosed, waitMs);
}

UINT __stdcall CTvThumbs::ThreadProc(void* self)
{
    SetThreadName(DWORD(-1), "TV thumbnails");
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    if (SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) {
        static_cast<CTvThumbs*>(self)->Run();
        CoUninitialize();
    }
    return 0;
}

void CTvThumbs::Run()
{
    std::unique_ptr<Reader> reader;
    CStringW opened;
    bool openedGpu = false;
    Look look = {};
    ULONGLONG lookAt = 0, paced = 0;
    for (;;) {
        const bool idle = WaitForSingleObject(m_hWake, !reader ? INFINITE : openedGpu ? kIdleGpuMs : kIdleMs) == WAIT_TIMEOUT;
        for (;;) {
            // the place moves on faster than pictures are of use: the newest one counts after a rest
            if (const ULONGLONG now = GetTickCount64(); reader && now < paced) {
                WaitForSingleObject(m_hAbort, static_cast<DWORD>(paced - now));
            }
            CStringW path;
            REFERENCE_TIME rt, place;
            bool haveKey = false;
            int width, rotation;
            Display display; // (gone before the file counts as closed)
            Effort effort;
            {
                std::lock_guard<std::mutex> lock(m_lock);
                path = m_path;
                rt = m_rtWant;
                place = m_rtPlace;
                width = m_nWidth;
                rotation = m_nRotation;
                effort = m_effort;
                m_rtWant = -1;
                if (rt >= 0) {
                    display = m_display;
                }
                ResetEvent(m_hAbort); // it did its work: nothing is being read here
                if (place >= 0 && FindExact(place)) {
                    place = -1;
                }
                haveKey = rt >= 0 && Find(rt);
                if (haveKey && place < 0) {
                    rt = -1; // had it before
                }
                if (rt >= 0) {
                    ResetEvent(m_hClosed);
                }
            }
            if (reader && (idle || path != opened || (rt >= 0 && effort.gpu != openedGpu))) {
                reader.reset();
                opened.Empty();
            }
            if (!reader && (path.IsEmpty() || rt < 0)) {
                SetEvent(m_hClosed);
            }
            if (path.IsEmpty() || rt < 0) {
                break;
            }
            if (!reader) {
                reader = std::make_unique<Reader>();
                opened = path;
                openedGpu = effort.gpu;
                look.fill(-1.0f);
                lookAt = 0;
                if (!reader->Open(path, openedGpu)) {
                    reader.reset();
                    opened.Empty();
                    std::lock_guard<std::mutex> lock(m_lock);
                    if (m_path == path) {
                        m_failed = path;
                        m_path.Empty();
                    }
                    continue;
                }
            }
            if (display.madVr && !display.pq && (lookAt == 0 || GetTickCount64() - lookAt > kLookMs)) {
                bool changed = false;
                const bool learned = LearnLook(display.madVr, look, changed);
                if (changed) {
                    std::lock_guard<std::mutex> lock(m_lock);
                    for (auto& p : m_cache) {
                        p->to = p->from - 1; // made anew when asked for; until then the last one stays on the screen
                    }
                }
                lookAt = GetTickCount64() - (learned ? 0 : kLookMs - 300); // else again soon
            }
            display.madVr.Release();
            reader->sink->SetLook(look, display.gamut, display.pq);
            const auto same = [&](REFERENCE_TIME time) { // a picture of that key frame that is still right, m_lock held
                return std::find_if(m_cache.begin(), m_cache.end(), [&](const auto& p) { return !p->exact && p->from == time && p->to >= p->from; });
            };
            const auto keep = [&](std::shared_ptr<Picture> picture) { // m_lock held
                m_cache.push_front(std::move(picture));
                size_t bytes = 0;
                for (size_t i = 0; i < m_cache.size(); i++) {
                    bytes += m_cache[i]->px.size() * sizeof(DWORD);
                    if (i > 0 && bytes > kCacheBytes) {
                        m_cache.resize(i);
                        break;
                    }
                }
            };
            if (haveKey) { // only the place itself is missing
                if (WaitForSingleObject(m_hWake, kRestMs) == WAIT_TIMEOUT) {
                    if (auto picture = reader->Exact(place, width, rotation, m_hAbort, m_hWake)) {
                        std::lock_guard<std::mutex> lock(m_lock);
                        if (m_path == path && m_nWidth == width && m_nRotation == rotation) {
                            picture->exact = true;
                            picture->from = picture->to = place;
                            keep(std::move(picture));
                        }
                    }
                }
                continue;
            }
            REFERENCE_TIME from = -1;
            const ULONGLONG started = GetTickCount64();
            auto picture = reader->At(rt, width, rotation, m_hAbort, [&](REFERENCE_TIME time) {
                std::lock_guard<std::mutex> lock(m_lock);
                return same(time) != m_cache.end();
            }, from);
            const auto& pace = kPace[std::clamp(effort.smooth, 0, 2)];
            paced = started + std::max(pace.ms, (GetTickCount64() - started) * pace.times);
            std::lock_guard<std::mutex> lock(m_lock);
            if (!picture && from >= 0) { // had this key frame, for an earlier place
                if (const auto it = same(from); it != m_cache.end()) {
                    (*it)->to = std::max((*it)->to, reader->LastPlaceOf(from, rt));
                }
            }
            if (picture && m_path == path && m_nWidth == width && m_nRotation == rotation) {
                picture->to = reader->LastPlaceOf(picture->from, rt);
                picture->from = std::min(picture->from, rt);
                auto known = std::find_if(m_cache.begin(), m_cache.end(), [&](const auto& p) { return !p->exact && p->from == picture->from; });
                if (known != m_cache.end()) { // the same key frame for a later place
                    picture->to = std::max(picture->to, (*known)->to);
                    m_cache.erase(known);
                }
                keep(std::move(picture));
            }
            if (place >= 0 && m_rtWant < 0 && m_path == path && Find(rt) && !FindExact(place)) {
                m_rtWant = rt; // the key frame is there: now the place itself
            }
        }
    }
}
