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
#include "TvMadVrVersion.h"
#include "TvLang.h"
#include "TvMode.h"
#include <bcrypt.h>
#include <vector>

#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "version.lib")

namespace
{
    // madVR files recognised by their SHA-256 (64-bit and 32-bit DLL of each build)
    struct KnownBuild {
        LPCWSTR sha256;
        LPCWSTR name;
        bool testBuild;
        LPCWSTR note;
    };
    const KnownBuild kKnown[] = {
        // the 0.92.17 release (madVR09217.zip), dated 2018-09-29
        { L"9F684BA984344D5F578E1590D7D0A62B6B93386598FDFEE6B5AE0AA560BF7164", L"0.92.17", false, L"" },
        { L"EDEED42DCFAAE84B9D827700862288B9B42066BCB5FACADB12175DE4BA6C3297", L"0.92.17", false, L"" },
        // madshi's HDR measurement build (madVRhdrMeasure210.zip), file version 0.92.17.0, dated 2026-02-11
        // (it stops working about February 2027)
        { L"C4093C6DFC2F549FAB5F08BC940587C6FCB35195F8A589B1130D58BF5E4460E4", L"0.92.17 test build 210", true, L"until Feb 2027" },
        { L"F7977AD599D34FD18C73CDF6AA5C7497306812A19488D3DB389D1FCD6C4E5B6C", L"0.92.17 test build 210", true, L"until Feb 2027" },
    };

    // A file of an unlisted build dated after this is a test build (the 0.92.17 release is from 2018;
    // its test builds keep its version number)
    const WORD kTestAfterYear = 2019;

    const CLSID kClsidMadVr = { 0xE1A8B82A, 0x32CE, 0x4B0D, { 0xBE, 0x0D, 0xAA, 0x68, 0xC7, 0x72, 0xE4, 0x23 } };

    // The madVR file: the one loaded in this process, else the registered one
    CStringW MadVrPath()
    {
#ifdef _WIN64
        HMODULE mod = GetModuleHandleW(L"madVR64.ax");
#else
        HMODULE mod = GetModuleHandleW(L"madVR.ax");
#endif
        wchar_t path[MAX_PATH] = {};
        if (mod && GetModuleFileNameW(mod, path, MAX_PATH)) {
            return path;
        }
        wchar_t clsid[64] = {};
        StringFromGUID2(kClsidMadVr, clsid, _countof(clsid));
        CStringW sub;
        sub.Format(L"CLSID\\%s\\InprocServer32", clsid);
        DWORD bytes = sizeof(path);
        // REG_EXPAND_SZ too (RegGetValue expands it): some installers register the path that way
        if (RegGetValueW(HKEY_CLASSES_ROOT, sub, nullptr, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, nullptr, path, &bytes) == ERROR_SUCCESS) {
            return path;
        }
        return L"";
    }

    CStringW FileVersion(const CStringW& path)
    {
        DWORD handle = 0;
        const DWORD size = GetFileVersionInfoSizeW(path, &handle);
        if (!size) {
            return L"";
        }
        std::vector<BYTE> data(size);
        VS_FIXEDFILEINFO* fi = nullptr;
        UINT len = 0;
        if (!GetFileVersionInfoW(path, 0, size, data.data()) || !VerQueryValueW(data.data(), L"\\", reinterpret_cast<void**>(&fi), &len) || !fi) {
            return L"";
        }
        CStringW v;
        v.Format(L"%u.%u.%u.%u", HIWORD(fi->dwFileVersionMS), LOWORD(fi->dwFileVersionMS), HIWORD(fi->dwFileVersionLS),
                 LOWORD(fi->dwFileVersionLS));
        return v;
    }

    CStringW Sha256(const CStringW& path)
    {
        CStringW out;
        HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                               FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
        if (f == INVALID_HANDLE_VALUE) {
            return out;
        }
        BCRYPT_ALG_HANDLE alg = nullptr;
        BCRYPT_HASH_HANDLE hash = nullptr;
        if (BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0)) &&
                BCRYPT_SUCCESS(BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0))) {
            std::vector<BYTE> buf(1 << 20);
            DWORD got = 0;
            bool ok = true;
            while (ReadFile(f, buf.data(), static_cast<DWORD>(buf.size()), &got, nullptr) && got > 0) {
                if (!BCRYPT_SUCCESS(BCryptHashData(hash, buf.data(), got, 0))) {
                    ok = false;
                    break;
                }
            }
            BYTE digest[32];
            if (ok && BCRYPT_SUCCESS(BCryptFinishHash(hash, digest, sizeof(digest), 0))) {
                for (BYTE b : digest) {
                    out.AppendFormat(L"%02X", b);
                }
            }
        }
        if (hash) {
            BCryptDestroyHash(hash);
        }
        if (alg) {
            BCryptCloseAlgorithmProvider(alg, 0);
        }
        CloseHandle(f);
        return out;
    }

    // "0.92.17.0" -> "0.92.17" (the fourth part is always 0 for madVR)
    CStringW ShortVersion(const CStringW& v)
    {
        int dots = 0;
        for (int i = 0; i < v.GetLength(); i++) {
            dots += v[i] == L'.' ? 1 : 0;
        }
        return (dots == 3 && v.Right(2) == L".0") ? v.Left(v.GetLength() - 2) : v;
    }
}

const TvMadVrBuild& CTvMadVrVersion::Detect()
{
    static TvMadVrBuild cached;
    static CStringW cachedKey;
    const CStringW path = MadVrPath();
    WIN32_FILE_ATTRIBUTE_DATA fa = {};
    if (path.IsEmpty() || !GetFileAttributesExW(path, GetFileExInfoStandard, &fa)) {
        cached = TvMadVrBuild();
        cachedKey.Empty();
        return cached;
    }
    CStringW key;
    key.Format(L"%s|%lu|%lu|%lu", path.GetString(), fa.nFileSizeLow, fa.ftLastWriteTime.dwLowDateTime, fa.ftLastWriteTime.dwHighDateTime);
    if (key == cachedKey) {
        return cached;
    }
    cachedKey = key;
    TvMadVrBuild b;
    b.found = true;
    b.path = path;
    b.version = FileVersion(path);
    SYSTEMTIME st = {};
    FileTimeToSystemTime(&fa.ftLastWriteTime, &st);
    b.date.Format(L"%04u-%02u-%02u", st.wYear, st.wMonth, st.wDay);
    const CStringW shortVer = ShortVersion(b.version.IsEmpty() ? CStringW(L"?") : b.version);
    const CStringW sha = Sha256(path);
    for (const KnownBuild& k : kKnown) {
        if (sha.CompareNoCase(k.sha256) == 0) {
            b.known = true;
            b.testBuild = k.testBuild;
            b.name = k.name;
            b.note = k.note;
        }
    }
    if (!b.known) {
        b.testBuild = st.wYear >= kTestAfterYear;
        b.name = b.testBuild ? shortVer + L" test build (" + b.date + L")" : shortVer;
    }
    cached = b;
    return cached;
}

int CTvMadVrVersion::Choice()
{
    return std::clamp(CTvMode::GetValue(_T("MadVrBuild"), 0), 0, 2);
}

bool CTvMadVrVersion::IsTestBuild()
{
    const int c = Choice();
    return c == 0 ? Detect().testBuild : c == 2;
}

CStringW CTvMadVrVersion::Summary()
{
    const TvMadVrBuild& b = Detect();
    if (!b.found) {
        return TvText(L"Not installed");
    }
    CStringW s = b.name;
    if (!b.note.IsEmpty()) {
        s += L" (" + b.note + L")";
    }
    if (Choice() != 0) {
        s += CStringW(L", ") + TvText(Choice() == 2 ? L"set to: test build" : L"set to: release");
    }
    return s;
}

CStringW CTvMadVrVersion::ChoiceText(int v)
{
    switch (v) {
        case 1:
            return L"Release";
        case 2:
            return L"Test build";
        default: {
            const TvMadVrBuild& b = Detect();
            CStringW s;
            if (b.found) {
                s.Format(TvFmt(L"Auto: %s"), b.name.GetString());
            } else {
                s = TvText(L"Auto (madVR not found)");
            }
            return s;
        }
    }
}
