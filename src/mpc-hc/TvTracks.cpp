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
#include "TvTracks.h"
#include "TvLang.h"
#include "MainFrm.h"
#include "mplayerc.h"
#include "../DSUtil/ISOLang.h"
#include "../DSUtil/MediaTypeEx.h"
#include "../Subtitles/RTS.h"
#include "../Subtitles/VobSubFile.h"
#include "../Subtitles/RLECodedSubtitle.h"
#include "../filters/switcher/AudioSwitcher/AudioSwitcher.h"
#include <moreuuids.h>

namespace
{
    CStringW LanguageName(LCID lcid)
    {
        CString s;
        if (lcid && lcid != LCID(-1)) {
            GetLocaleString(lcid, LOCALE_SENGLANGUAGE, s);
        }
        return CStringW(s);
    }

    // Stream names come from the splitter ("A: English [eng] ..." style) or the subtitle file.
    CStringW CleanName(const CStringW& raw)
    {
        CStringW name(raw);
        name.Replace(L"\t", L" - ");
        name.Trim();
        if (name.GetLength() > 2 && name[1] == L':' && (name[0] == L'A' || name[0] == L'S')) {
            name = name.Mid(2).Trim();
        }
        return name;
    }

    // LAV Splitter adds "No subtitles" and "Forced Subtitles (auto)" to the file's subtitle tracks
    bool IsVirtualSubtitle(const CStringW& raw)
    {
        CStringW name = CleanName(raw);
        name.MakeLower();
        return name == L"no subtitles" || name.Find(L"forced subtitles (auto)") == 0;
    }

    void NameFlags(const CStringW& name, bool& isDefault, bool& isForced)
    {
        CStringW lower(name);
        lower.MakeLower();
        isDefault = lower.Find(L"default") >= 0;
        isForced = lower.Find(L"forced") >= 0;
    }

    const WAVEFORMATEX* GetWfe(const AM_MEDIA_TYPE* pmt)
    {
        if (pmt && pmt->formattype == FORMAT_WaveFormatEx && pmt->pbFormat && pmt->cbFormat >= sizeof(WAVEFORMATEX)) {
            return reinterpret_cast<const WAVEFORMATEX*>(pmt->pbFormat);
        }
        return nullptr;
    }

    CStringW AudioCodec(const AM_MEDIA_TYPE* pmt)
    {
        if (!pmt) {
            return L"";
        }
        const WAVEFORMATEX* wfe = GetWfe(pmt);
        CStringW codec(CMediaTypeEx::GetAudioCodecName(pmt->subtype, wfe ? wfe->wFormatTag : 0));
        if (codec == L"Dolby AC3") {
            codec = L"Dolby Digital";
        } else if (codec == L"DD+") {
            codec = L"Dolby Digital+";
        } else if (codec.Left(2) == L"0x") {
            codec.Empty(); // unknown; the raw name usually says more
        }
        return codec;
    }

    CStringW AudioChannels(const AM_MEDIA_TYPE* pmt)
    {
        const WAVEFORMATEX* wfe = GetWfe(pmt);
        if (!wfe || wfe->nChannels == 0) {
            return L"";
        }
        int n = wfe->nChannels;
        int lfe = 0;
        if (wfe->wFormatTag == WAVE_FORMAT_EXTENSIBLE && pmt->cbFormat >= sizeof(WAVEFORMATEXTENSIBLE)) {
            lfe = (reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(wfe)->dwChannelMask & SPEAKER_LOW_FREQUENCY) ? 1 : 0;
        } else if (n == 6 || n == 8) {
            lfe = 1; // 5.1 / 7.1 without a channel mask
        }
        CStringW s;
        s.Format(L"%d.%d", n - lfe, lfe);
        return s;
    }

    CStringW SubtitleFormatFromType(const AM_MEDIA_TYPE* pmt)
    {
        if (!pmt) {
            return L"";
        }
        const GUID& st = pmt->subtype;
        if (st == MEDIASUBTYPE_UTF8) {
            return L"SRT";
        } else if (st == MEDIASUBTYPE_SSA) {
            return L"SSA";
        } else if (st == MEDIASUBTYPE_ASS || st == MEDIASUBTYPE_ASS2) {
            return L"ASS";
        } else if (st == MEDIASUBTYPE_HDMVSUB) {
            return L"PGS";
        } else if (st == MEDIASUBTYPE_VOBSUB || st == MEDIASUBTYPE_DVD_SUBPICTURE) {
            return L"VobSub";
        } else if (st == MEDIASUBTYPE_DVB_SUBTITLES) {
            return L"DVB";
        } else if (st == MEDIASUBTYPE_WEBVTT) {
            return L"WebVTT";
        }
        return CStringW(CMediaTypeEx::GetSubtitleCodecName(st));
    }

    CStringW SubtitleFormatFromStream(ISubStream* pSubStream)
    {
        CLSID clsid;
        if (!pSubStream || FAILED(pSubStream->GetClassID(&clsid))) {
            return L"";
        }
        if (clsid == __uuidof(CRenderedTextSubtitle)) {
            auto pRTS = static_cast<CRenderedTextSubtitle*>(pSubStream);
            switch (pRTS->m_subtitleType) {
                case Subtitle::SRT: return L"SRT";
                case Subtitle::SSA: return L"SSA";
                case Subtitle::ASS: return L"ASS";
                case Subtitle::VTT: return L"WebVTT";
                case Subtitle::SUB: return L"SUB";
                case Subtitle::SMI: return L"SAMI";
                case Subtitle::USF: return L"USF";
                default: return L"Text";
            }
        } else if (clsid == __uuidof(CVobSubFile) || clsid == __uuidof(CVobSubStream)) {
            return L"VobSub";
        } else if (clsid == __uuidof(CRLECodedSubtitle)) {
            return L"PGS";
        }
        return L"";
    }

    // "Japanese - TrueHD 7.1 - Default"; falls back to the cleaned raw name when there is no language.
    TvTrack MakeTrack(int index, LCID lcid, const CStringW& rawName, const CStringW& format, bool isCurrent)
    {
        TvTrack t;
        t.index = index;
        t.isCurrent = isCurrent;

        CStringW clean = CleanName(rawName);
        CStringW lang = LanguageName(lcid);
        bool isDefault = false, isForced = false;
        NameFlags(clean, isDefault, isForced);

        CStringW title = !lang.IsEmpty() ? CStringW(TvText(lang)) : clean; // the language's name in the interface language
        if (title.IsEmpty()) {
            title.Format(TvFmt(L"Track %d"), index + 1);
        }
        if (!format.IsEmpty()) {
            title += L" - " + format;
        }
        if (isForced) {
            title += CStringW(L" - ") + TvText(L"Forced");
        }
        if (isDefault) {
            title += CStringW(L" - ") + TvText(L"Default");
        }
        t.title = title;
        t.lcid = lcid != LCID(-1) ? lcid : 0;
        t.name = clean;
        t.format = format;
        t.forced = isForced;

        // Keep the full original name visible (it carries titles like "Commentary").
        // Without a language the title already is that name.
        if (!lang.IsEmpty() && !clean.IsEmpty() && clean.CompareNoCase(lang) != 0) {
            t.detail = clean;
        }
        return t;
    }
}

bool CTvTracks::GetAudio(CMainFrame* pMainFrame, std::vector<TvTrack>& tracks)
{
    tracks.clear();
    if (pMainFrame->GetLoadState() != MLS::LOADED || pMainFrame->GetPlaybackMode() == PM_DVD) {
        return false;
    }
    IAMStreamSelect* pSS = pMainFrame->m_graph.m_pAudioSwitcherSS;
    DWORD cStreams = 0;
    if (!pSS || FAILED(pSS->Count(&cStreams)) || cStreams == 0) {
        return false;
    }
    for (long i = 0; i < (long)cStreams; i++) {
        AM_MEDIA_TYPE* pmt = nullptr;
        DWORD dwFlags = 0;
        LCID lcid = 0;
        CComHeapPtr<WCHAR> pName;
        if (FAILED(pSS->Info(i, &pmt, &dwFlags, &lcid, nullptr, &pName, nullptr, nullptr))) {
            break;
        }
        CStringW format = AudioCodec(pmt);
        CStringW channels = AudioChannels(pmt);
        if (!channels.IsEmpty()) {
            format += format.IsEmpty() ? channels : L" " + channels;
        }
        bool isCurrent = (dwFlags & (AMSTREAMSELECTINFO_ENABLED | AMSTREAMSELECTINFO_EXCLUSIVE)) != 0;
        tracks.push_back(MakeTrack(i, lcid, pName ? CStringW(pName) : CStringW(), format, isCurrent));
        if (pmt) {
            DeleteMediaType(pmt);
        }
    }
    return !tracks.empty();
}

void CTvTracks::SelectAudio(CMainFrame* pMainFrame, int index)
{
    pMainFrame->SetAudioTrackIdx(index);
}

// VSFilter / XySubFilter draw the subtitles: the player has no tracks of its own then
bool CTvTracks::HasSubtitleFilter(CMainFrame* pMainFrame)
{
    if (pMainFrame->GetLoadState() != MLS::LOADED || pMainFrame->m_fAudioOnly || pMainFrame->GetPlaybackMode() != PM_FILE ||
            !pMainFrame->m_subs.m_pSubStreams.IsEmpty()) {
        return false;
    }
    const auto renderer = AfxGetAppSettings().GetSubtitleRenderer();
    return pMainFrame->m_subs.m_pDVS || ((renderer == CAppSettings::SubtitleRenderer::VS_FILTER || renderer == CAppSettings::SubtitleRenderer::XY_SUB_FILTER) &&
                                         CAppSettings::IsSubtitleRendererRegistered(renderer));
}

// The filter's own list ("languages") has the subtitle files it loaded, then one entry for each connected
// subtitle pin: that is the stream the splitter sends
int CTvTracks::FilterFileCount(CMainFrame* pMainFrame)
{
    const auto& pDVS = pMainFrame->m_subs.m_pDVS;
    int count = 0;
    if (!pDVS || FAILED(pDVS->get_LanguageCount(&count))) {
        return 0;
    }
    if (CComQIPtr<IBaseFilter> pBF = pDVS) {
        BeginEnumPins(pBF, pEP, pPin) {
            PIN_DIRECTION dir;
            CComPtr<IPin> pTo;
            CMediaType mt;
            if (SUCCEEDED(pPin->QueryDirection(&dir)) && dir == PINDIR_INPUT && SUCCEEDED(pPin->ConnectedTo(&pTo)) && pTo &&
                    SUCCEEDED(pPin->ConnectionMediaType(&mt)) && (mt.majortype == MEDIATYPE_Subtitle || mt.majortype == MEDIATYPE_Text)) {
                count--;
            }
        }
        EndEnumPins;
    }
    return std::max(0, count);
}

// The splitter's streams in the order of CMainFrame::SetupNavStreamSelectSubMenu / OnNavStreamSelectSubMenu
// (group 2), then the filter's files
void CTvTracks::GetFilterSubtitles(CMainFrame* pMainFrame, std::vector<TvTrack>& tracks, bool& subtitlesOn)
{
    const auto& pDVS = pMainFrame->m_subs.m_pDVS;
    bool hidden = false;
    subtitlesOn = !(pDVS && SUCCEEDED(pDVS->get_HideSubtitles(&hidden)) && hidden);
    const int files = FilterFileCount(pMainFrame);
    int selected = 0;
    if (files > 0) {
        pDVS->get_SelectedLanguage(&selected);
    }
    const bool fileShown = files > 0 && selected < files;
    const auto& graph = pMainFrame->m_graph;
    for (IAMStreamSelect* pSS : { graph.m_pSplitterSS.p, graph.m_pOtherSS[0].p, graph.m_pOtherSS[1].p }) {
        DWORD cStreams = 0;
        if (!pSS || !tracks.empty() || FAILED(pSS->Count(&cStreams))) {
            continue;
        }
        for (long i = 0; i < static_cast<long>(cStreams); i++) {
            AM_MEDIA_TYPE* pmt = nullptr;
            DWORD dwFlags = 0, dwGroup = 0;
            LCID lcid = 0;
            CComHeapPtr<WCHAR> pName;
            if (FAILED(pSS->Info(i, &pmt, &dwFlags, &lcid, &dwGroup, &pName, nullptr, nullptr))) {
                continue;
            }
            if (dwGroup == 2 && pName) {
                TvTrack t = MakeTrack(static_cast<int>(tracks.size()), lcid, CStringW(pName), SubtitleFormatFromType(pmt), subtitlesOn && dwFlags != 0 && !fileShown);
                const CStringW source = TvText(L"Embedded");
                t.detail = t.detail.IsEmpty() ? source : source + L"  -  " + t.detail;
                t.isVirtual = IsVirtualSubtitle(CStringW(pName));
                tracks.push_back(t);
            }
            if (pmt) {
                DeleteMediaType(pmt);
            }
        }
    }
    for (int i = 0; i < files; i++) {
        CComHeapPtr<WCHAR> pName;
        pDVS->get_LanguageName(i, &pName);
        const CStringW name = pName ? CStringW(pName) : CStringW();
        // the file name's ending, often a language code ("film.pl.srt" = "pl")
        const LCID lcid = name.GetLength() == 2 ? ISOLang::ISO6391ToLcid(CStringA(name)) : name.GetLength() == 3 ? ISOLang::ISO6392ToLcid(CStringA(name)) : 0;
        TvTrack t = MakeTrack(static_cast<int>(tracks.size()), lcid, name, L"", subtitlesOn && selected == i);
        const CStringW source = TvText(L"External file");
        t.detail = t.detail.IsEmpty() ? source : source + L"  -  " + t.detail;
        t.external = true;
        tracks.push_back(t);
    }
}

void CTvTracks::SelectFilterSubtitle(CMainFrame* pMainFrame, int index)
{
    const auto& pDVS = pMainFrame->m_subs.m_pDVS;
    std::vector<TvTrack> tracks;
    bool on = false;
    GetFilterSubtitles(pMainFrame, tracks, on);
    if (pDVS) {
        pDVS->put_HideSubtitles(index < 0);
    } else if (index < 0) { // the filter isn't loaded for this file: the splitter's "No subtitles"
        const auto it = std::find_if(tracks.begin(), tracks.end(), [](const TvTrack& t) { return t.isVirtual; });
        index = it != tracks.end() ? it->index : -1;
    }
    if (index < 0 || index >= static_cast<int>(tracks.size())) {
        return;
    }
    const int files = FilterFileCount(pMainFrame), streams = static_cast<int>(tracks.size()) - files;
    if (index >= streams) {
        pDVS->put_SelectedLanguage(index - streams);
        return;
    }
    pMainFrame->SendMessage(WM_COMMAND, ID_SUBTITLES_SUBITEM_START + index); // as its entry in the Subtitles menu
    if (files > 0) {
        pDVS->put_SelectedLanguage(files); // from a file to the stream
    }
}

bool CTvTracks::GetSubtitles(CMainFrame* pMainFrame, std::vector<TvTrack>& tracks, bool& subtitlesOn)
{
    tracks.clear();
    if (HasSubtitleFilter(pMainFrame)) {
        GetFilterSubtitles(pMainFrame, tracks, subtitlesOn);
        return true;
    }
    subtitlesOn = AfxGetAppSettings().fEnableSubtitles;
    if (pMainFrame->GetLoadState() != MLS::LOADED || pMainFrame->m_fAudioOnly || !pMainFrame->m_graph.m_pCAP) {
        return false;
    }

    const int current = pMainFrame->m_subs.GetCurrentSubtitleTrackIdx();
    int idx = 0;
    // Where each track comes from, on its second line: in the file, or a separate subtitle file
    auto withSource = [](TvTrack t, bool external) {
        const CStringW source = TvText(external ? L"External file" : L"Embedded");
        t.detail = t.detail.IsEmpty() ? source : source + L"  -  " + t.detail;
        t.external = external;
        return t;
    };

    // Same enumeration order as CMainFrame::GetCurrentSubtitleTrackIdx / SetSubtitle.
    POSITION pos = pMainFrame->m_subs.m_pSubStreams.GetHeadPosition();
    while (pos) {
        SubtitleInput& subInput = pMainFrame->m_subs.m_pSubStreams.GetNext(pos);
        if (CComQIPtr<IAMStreamSelect> pSSF = subInput.pSourceFilter) {
            DWORD cStreams = 0;
            if (FAILED(pSSF->Count(&cStreams))) {
                continue;
            }
            for (int j = 0; j < (int)cStreams; j++) {
                AM_MEDIA_TYPE* pmt = nullptr;
                DWORD dwFlags = 0, dwGroup = 0;
                LCID lcid = 0;
                CComHeapPtr<WCHAR> pName;
                if (FAILED(pSSF->Info(j, &pmt, &dwFlags, &lcid, &dwGroup, &pName, nullptr, nullptr))) {
                    continue;
                }
                if (dwGroup == 2) {
                    tracks.push_back(withSource(MakeTrack(idx, lcid, pName ? CStringW(pName) : CStringW(),
                                                          SubtitleFormatFromType(pmt), subtitlesOn && idx == current), false));
                    tracks.back().isVirtual = IsVirtualSubtitle(pName ? CStringW(pName) : CStringW());
                    idx++;
                }
                if (pmt) {
                    DeleteMediaType(pmt);
                }
            }
        } else if (CComPtr<ISubStream> pSubStream = subInput.pSubStream) {
            CStringW format = SubtitleFormatFromStream(pSubStream);
            for (int j = 0, cnt = pSubStream->GetStreamCount(); j < cnt; j++) {
                CComHeapPtr<WCHAR> pName;
                LCID lcid = 0;
                if (FAILED(pSubStream->GetStreamInfo(j, &pName, &lcid))) {
                    pName.Free();
                    lcid = 0;
                }
                // tracks inside the file can also arrive this way (MPC-HC's own renderer); subtitle
                // files MPC-HC loaded itself are listed in m_ExternalSubstreams
                const auto& ext = pMainFrame->m_subs.m_ExternalSubstreams;
                const bool external = std::find(ext.begin(), ext.end(), static_cast<ISubStream*>(pSubStream)) != ext.end();
                tracks.push_back(withSource(MakeTrack(idx, lcid, pName ? CStringW(pName) : CStringW(), format,
                                                      subtitlesOn && idx == current), external));
                idx++;
            }
        }
    }
    return true;
}

void CTvTracks::SelectSubtitle(CMainFrame* pMainFrame, int index)
{
    if (HasSubtitleFilter(pMainFrame)) {
        SelectFilterSubtitle(pMainFrame, index);
        return;
    }
    pMainFrame->m_subs.SetSubtitleTrackIdx(index);
}

bool CTvTracks::GetSubtitleDelay(CMainFrame* pMainFrame, int& delayMs)
{
    delayMs = 0;
    if (pMainFrame->GetLoadState() != MLS::LOADED) {
        return false;
    }
    if (pMainFrame->m_subs.m_pDVS) {
        int speedMul = 0, speedDiv = 0;
        return SUCCEEDED(pMainFrame->m_subs.m_pDVS->get_SubtitleTiming(&delayMs, &speedMul, &speedDiv));
    }
    if (pMainFrame->m_graph.m_pCAP) {
        delayMs = pMainFrame->m_graph.m_pCAP->GetSubtitleDelay();
        return true;
    }
    return false;
}

void CTvTracks::ChangeSubtitleDelay(CMainFrame* pMainFrame, int deltaMs)
{
    pMainFrame->m_subs.SetSubtitleDelay(deltaMs, true);
}

bool CTvTracks::GetAudioDelay(CMainFrame* pMainFrame, int& delayMs)
{
    delayMs = 0;
    if (pMainFrame->GetLoadState() != MLS::LOADED) {
        return false;
    }
    CComQIPtr<IAudioSwitcherFilter> pASF = FindFilter(__uuidof(CAudioSwitcherFilter), pMainFrame->m_graph.m_pGB);
    if (!pASF) {
        return false;
    }
    delayMs = static_cast<int>(pASF->GetAudioTimeShift() / 10000); // REFERENCE_TIME -> ms
    return true;
}

void CTvTracks::ChangeAudioDelay(CMainFrame* pMainFrame, int deltaMs)
{
    int current = 0;
    if (GetAudioDelay(pMainFrame, current)) {
        pMainFrame->SetAudioDelay(static_cast<REFERENCE_TIME>(current + deltaMs) * 10000);
    }
}

CStringW CTvTracks::CurrentAudioSummary(CMainFrame* pMainFrame)
{
    std::vector<TvTrack> tracks;
    if (GetAudio(pMainFrame, tracks)) {
        for (const auto& t : tracks) {
            if (t.isCurrent) {
                return t.title;
            }
        }
    }
    return L"";
}

CStringW CTvTracks::CurrentSubtitleSummary(CMainFrame* pMainFrame)
{
    std::vector<TvTrack> tracks;
    bool on = false;
    if (!GetSubtitles(pMainFrame, tracks, on)) {
        return TvText(L"Not available");
    }
    if (!on) {
        return TvText(L"Off");
    }
    for (const auto& t : tracks) {
        if (t.isCurrent) {
            return t.title;
        }
    }
    return TvText(tracks.empty() ? L"None" : L"Off");
}

namespace
{
    // Launch switches: 0 = not given; subtitles: -1 = off
    int g_launchAudio = 0;
    int g_launchSubtitle = 0;
    bool g_launchGiven = false; // the file now playing came with a switch

    // The tracks to go on with in the next file (KeepFor)
    struct KeptTrack {
        bool given = false;
        bool off = false; // subtitles off
        TvTrack track;
        int nth = 0, count = 0; // its place among the tracks of its language
    };
    KeptTrack g_keptAudio, g_keptSubtitle;
    CStringW g_keptFile;
    // One that a file had no match for goes on to the file after it, unless another track was picked meanwhile
    struct MissedTrack {
        CStringW file;
        KeptTrack kept;
        int playing = -1; // what the player chose instead, -1 = none
    };
    MissedTrack g_missedAudio, g_missedSubtitle;

    bool SameLanguage(const TvTrack& a, const TvTrack& b)
    {
        if (a.isVirtual || b.isVirtual || !a.lcid || !b.lcid) { // no language: only the same name says it's the same
            return a.isVirtual == b.isVirtual && !a.lcid == !b.lcid && !a.name.IsEmpty() && a.name.CompareNoCase(b.name) == 0;
        }
        return PRIMARYLANGID(LANGIDFROMLCID(a.lcid)) == PRIMARYLANGID(LANGIDFROMLCID(b.lcid));
    }

    bool NameHas(const TvTrack& t, std::initializer_list<LPCWSTR> words)
    {
        CStringW lower(t.name);
        lower.MakeLower();
        return std::any_of(words.begin(), words.end(), [&](LPCWSTR w) { return lower.Find(w) >= 0; });
    }

    void Place(const std::vector<TvTrack>& tracks, const TvTrack& track, int& nth, int& count)
    {
        nth = count = 0;
        for (const TvTrack& t : tracks) {
            if (SameLanguage(t, track)) {
                count++;
                if (t.index == track.index) {
                    nth = count;
                }
            }
        }
    }

    KeptTrack Keep(const std::vector<TvTrack>& tracks)
    {
        KeptTrack kept;
        for (const TvTrack& t : tracks) {
            if (t.isCurrent) {
                kept.given = true;
                kept.track = t;
                Place(tracks, t, kept.nth, kept.count);
                break;
            }
        }
        return kept;
    }

    int PlayingIndex(const std::vector<TvTrack>& tracks)
    {
        const auto it = std::find_if(tracks.begin(), tracks.end(), [](const TvTrack& t) { return t.isCurrent; });
        return it != tracks.end() ? it->index : -1;
    }

    KeptTrack KeepOrMissed(const std::vector<TvTrack>& tracks, const MissedTrack& missed, const CStringW& playing)
    {
        return missed.kept.given && missed.file == playing && missed.playing == PlayingIndex(tracks) ? missed.kept : Keep(tracks);
    }

    // The track most like the kept one, or null. Language and kind have to be the same: a commentary, or subtitles
    // for the foreign parts only (forced), never stand in for the normal track.
    const TvTrack* FindKept(const KeptTrack& kept, const std::vector<TvTrack>& tracks)
    {
        const std::initializer_list<LPCWSTR> commentary = { L"comment" }, hearing = { L"sdh", L"hearing", L"(cc)", L"[cc]" };
        const TvTrack* best = nullptr;
        int bestScore = -1;
        for (const TvTrack& t : tracks) {
            if (!SameLanguage(t, kept.track) || t.forced != kept.track.forced || NameHas(t, commentary) != NameHas(kept.track, commentary)) {
                continue;
            }
            int nth, count;
            Place(tracks, t, nth, count);
            const int score = (t.name.CompareNoCase(kept.track.name) == 0 ? 16 : 0) + (t.lcid == kept.track.lcid ? 8 : 0) +
                              (NameHas(t, hearing) == NameHas(kept.track, hearing) ? 8 : 0) + (count == kept.count && nth == kept.nth ? 4 : 0) +
                              (t.format == kept.track.format ? 2 : 0) + (t.external == kept.track.external ? 1 : 0);
            if (score > bestScore) {
                best = &t;
                bestScore = score;
            }
        }
        return best;
    }

    // A whole positive number, else 0
    int PositiveNumber(const CString& value)
    {
        CString v(value);
        v.Trim();
        if (v.IsEmpty() || v.GetLength() > 4 || v.SpanIncluding(_T("0123456789")).GetLength() != v.GetLength()) {
            return 0;
        }
        return _ttoi(v);
    }
}

bool CTvTracks::ParseLaunchSwitch(const CString& name, const CString& value)
{
    if (name == _T("audiotrack")) {
        g_launchAudio = PositiveNumber(value);
        return true;
    }
    if (name == _T("subtitletrack")) {
        CString v(value);
        v.Trim();
        g_launchSubtitle = v.CompareNoCase(_T("off")) == 0 ? -1 : PositiveNumber(v);
        return true;
    }
    return false;
}

void CTvTracks::ClearLaunchSwitches()
{
    g_launchAudio = 0;
    g_launchSubtitle = 0;
}

bool CTvTracks::LaunchSwitchesGiven()
{
    return g_launchGiven;
}

void CTvTracks::ApplyLaunchSwitches(CMainFrame* pMainFrame)
{
    // once, for the file the command line opened
    const int audio = g_launchAudio, subtitle = g_launchSubtitle;
    ClearLaunchSwitches();
    g_launchGiven = ApplyKept(pMainFrame) || audio != 0 || subtitle != 0;
    SelectNth(pMainFrame, audio, subtitle);
}

void CTvTracks::KeepFor(CMainFrame* pMainFrame, const CStringW& file)
{
    g_keptAudio = g_keptSubtitle = KeptTrack();
    g_keptFile = file;
    if (file.IsEmpty() || !pMainFrame || pMainFrame->GetPlaybackMode() != PM_FILE) {
        return;
    }
    const CStringW playing(pMainFrame->m_wndPlaylistBar.GetCurFileName());
    std::vector<TvTrack> tracks;
    if (GetAudio(pMainFrame, tracks)) {
        g_keptAudio = KeepOrMissed(tracks, g_missedAudio, playing);
    }
    bool on = false;
    if (GetSubtitles(pMainFrame, tracks, on)) {
        if (on) {
            g_keptSubtitle = KeepOrMissed(tracks, g_missedSubtitle, playing);
        } else {
            g_keptSubtitle.given = g_keptSubtitle.off = true;
        }
    }
}

// Once, for the file just opened. Returns whether something was decided here.
bool CTvTracks::ApplyKept(CMainFrame* pMainFrame)
{
    const CStringW file = g_keptFile;
    g_keptFile.Empty();
    g_missedAudio = g_missedSubtitle = MissedTrack();
    if (file.IsEmpty() || !pMainFrame || pMainFrame->GetPlaybackMode() != PM_FILE || file != CStringW(pMainFrame->m_wndPlaylistBar.GetCurFileName())) {
        return false; // another file was opened instead
    }
    bool found = false;
    std::vector<TvTrack> tracks;
    if (g_keptAudio.given && GetAudio(pMainFrame, tracks)) {
        if (const TvTrack* t = FindKept(g_keptAudio, tracks)) {
            found = true;
            if (!t->isCurrent) {
                SelectAudio(pMainFrame, t->index);
            }
        } else {
            g_missedAudio = { file, g_keptAudio, PlayingIndex(tracks) };
        }
    }
    bool on = false;
    if (g_keptSubtitle.given && GetSubtitles(pMainFrame, tracks, on)) {
        const TvTrack* t = g_keptSubtitle.off ? nullptr : FindKept(g_keptSubtitle, tracks);
        found |= g_keptSubtitle.off || t;
        if (g_keptSubtitle.off ? on : (t && !t->isCurrent)) {
            SelectSubtitle(pMainFrame, t ? t->index : -1);
        }
        if (!g_keptSubtitle.off && !t) {
            g_missedSubtitle = { file, g_keptSubtitle, PlayingIndex(tracks) };
        }
    }
    return found;
}

void CTvTracks::SelectNth(CMainFrame* pMainFrame, int audio, int subtitle)
{
    if (!pMainFrame || pMainFrame->GetPlaybackMode() != PM_FILE) {
        return;
    }

    if (audio > 0) {
        std::vector<TvTrack> tracks;
        if (GetAudio(pMainFrame, tracks) && audio <= static_cast<int>(tracks.size()) && !tracks[audio - 1].isCurrent) {
            SelectAudio(pMainFrame, tracks[audio - 1].index);
        }
    }

    if (subtitle != 0) {
        std::vector<TvTrack> tracks;
        bool on = false;
        if (!GetSubtitles(pMainFrame, tracks, on)) {
            return;
        }
        if (subtitle < 0) {
            if (on) {
                SelectSubtitle(pMainFrame, -1);
            }
            return;
        }
        int n = 0;
        for (const TvTrack& t : tracks) {
            if (t.external || t.isVirtual) {
                continue;
            }
            if (++n == subtitle) {
                if (!t.isCurrent) {
                    SelectSubtitle(pMainFrame, t.index);
                }
                return;
            }
        }
    }
}
