#pragma once
#include <audiosessiontypes.h>
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <dwmapi.h>
#include <dxgi1_6.h>
#include <ppl.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <tuple>
#include <vector>
#pragma comment(lib,"dwmapi.lib")
#undef min
#undef max



// {1884E6DC-2AE3-4499-A3D7-1A27E3B2AC39}
inline static const GUID MyFakeFmt =
{ 0x1884e6dc, 0x2ae3, 0x4499, { 0xa3, 0xd7, 0x1a, 0x27, 0xe3, 0xb2, 0xac, 0x39 } };

// {7F478D2D-9EBF-4B9A-B2F3-83800263BB86}
inline static const GUID MFVideoFormat_RGB10 =
{ 0x7f478d2d, 0x9ebf, 0x4b9a, { 0xb2, 0xf3, 0x83, 0x80, 0x2, 0x63, 0xbb, 0x86 } };



#ifdef TURBO_PLAY_SC
#include "..\\ca\\vistamixers.hpp"
#else


class AHANDLE
{
private:
    HANDLE hX = INVALID_HANDLE_VALUE;

public:

    AHANDLE()
    {
        hX = INVALID_HANDLE_VALUE;
    }
    ~AHANDLE()
    {
        Close();
    }
    AHANDLE(const AHANDLE& h)
    {
        // INVALID_HANDLE_VALUE is also the pseudo handle of the current process, don't duplicate it
        if (h.hX != INVALID_HANDLE_VALUE)
            DuplicateHandle(GetCurrentProcess(), h.hX, GetCurrentProcess(), &hX, 0, 0, DUPLICATE_SAME_ACCESS);
    }
    AHANDLE(AHANDLE&& h)
    {
        hX = h.hX;
        h.hX = INVALID_HANDLE_VALUE;
    }
    AHANDLE(HANDLE hY)
    {
        hX = hY;
    }
    AHANDLE& operator =(const AHANDLE& h)
    {
        if (this == &h)
            return *this;
        Close();
        if (h.hX != INVALID_HANDLE_VALUE)
            DuplicateHandle(GetCurrentProcess(), h.hX, GetCurrentProcess(), &hX, 0, 0, DUPLICATE_SAME_ACCESS);
        return *this;
    }
    AHANDLE& operator =(AHANDLE&& h)
    {
        if (this == &h)
            return *this;
        Close();
        hX = h.hX;
        h.hX = INVALID_HANDLE_VALUE;
        return *this;
    }

    void Close()
    {
        if (hX != INVALID_HANDLE_VALUE)
            CloseHandle(hX);
        hX = INVALID_HANDLE_VALUE;
    }

    operator bool() const
    {
        if (hX == INVALID_HANDLE_VALUE)
            return false;
        return true;
    }
    operator HANDLE() const
    {
        return hX;
    }


};

struct REBUFFERLOCK
{
    std::recursive_mutex* mm;
    REBUFFERLOCK(std::recursive_mutex& m)
    {
        mm = &m;
        m.lock();
    }
    ~REBUFFERLOCK()
    {
        mm->unlock();
    }
};



template <typename T = float>
class MIXBUFFER
{
    T* m = 0;
    unsigned int count = 0;
public:

    friend struct REBUFFER;

    unsigned int Count() { return count; }
    MIXBUFFER(T* f = 0)
    {
        Set(f);
    }
    void Set(T* f)
    {
        m = f;
    }
    void Reset(unsigned long long samples)
    {
        if (m)
            memset(m, 0, (size_t)(samples * sizeof(T)));
        count = 0;
    }
    void Put(T* data, unsigned long long samples, bool ForceIfEmpty = false, float VOut = 1.0f)
    {
        if (!m)
            return;
        if (!samples)
            return;

        // If null, do nothing
        if (ForceIfEmpty == false && data)
        {
            bool Silence = true;
            for (unsigned long long ismp = 0; ismp < samples; ismp++)
            {
                if (data[ismp] > 0.001f || data[ismp] < -0.001f)
                {
                    Silence = false;
                    break;
                }
            }
            if (Silence)
                return;
        }
        if (ForceIfEmpty == false && !data)
            return;

        if (data)
        {
            if (count == 0 && VOut >= 0.99f && VOut <= 1.01f)
                memcpy(m, data, (size_t)(samples * sizeof(T)));
            else
            {
                for (unsigned long long s = 0; s < samples; s++)
                {
                    m[s] += data[s] * VOut;
                }
            }
        }
        else
        {
            if (count == 0)
                memset(m, 0, (size_t)(samples * sizeof(T)));
            else
            {
            }
        }
        count++;
    }
    T* Fin(unsigned long long samples, float* A = 0)
    {
        if (count <= 1 && A == 0)
        {
            count = 0;
            return m;
        }
        if (!m)
            return m;

        float V = 0;
        for (unsigned long long s = 0; s < samples; s++)
        {
            if (count > 0)
                m[s] /= (float)count;
            if (A)
            {
                auto ff = fabs(m[s]);
                if (ff <= 1.0f && ff > V)
                    V = ff;
            }
        }
        if (A && samples)
            *A = V;
        count = 0;
        return m;
    }

};

template <typename T>
inline T Peak(T* d, size_t s)
{
    T mm = 0;
    for (size_t i = 0; i < s; i++)
    {
        auto fa = fabs(d[i]);
        if (fa > mm)
            mm = fa;
    }
    return mm;
}




struct REBUFFER
{
    std::recursive_mutex m;
    std::vector<char> d;
    AHANDLE Has = CreateEvent(0, TRUE, 0, 0);
    MIXBUFFER<float> mb;

    void FinMix(size_t sz, float* A = 0)
    {
        mb.Fin(sz / sizeof(float), A);
    }

    size_t PushX(const char* dd, size_t sz, float* A = 0, float V = 1.0f)
    {
        REBUFFERLOCK l(m);
        auto s = d.size();
        d.resize(s + sz);
        if (dd)
            memcpy(d.data() + s, dd, sz);
        else
            memset(d.data() + s, 0, sz);

        char* a1 = d.data();
        a1 += s;
        mb.Set((float*)a1);
        mb.count = 1;

        SetEvent(Has);

        float* b = (float*)(d.data() + s);
        if (V > 1.01f || V < 0.99f)
        {
            auto st = sz / sizeof(float);
            for (size_t i = 0; i < st; i++)
                b[i] *= V;
        }
        if (A)
        {
            *A = Peak<float>(b, sz / sizeof(float));
        }


        return s + sz;
    }

    size_t Av()
    {
        REBUFFERLOCK l(m);
        return d.size();
    }

    size_t PopX(char* trg, size_t sz, DWORD wi = 0, bool NR = false)
    {
        if (wi)
            WaitForSingleObject(Has, wi);
        REBUFFERLOCK l(m);
        if (sz >= d.size())
            sz = d.size();
        if (sz == 0)
            return 0;
        if (trg)
            memcpy(trg, d.data(), sz);
        if (NR == false)
            d.erase(d.begin(), d.begin() + sz);
        if (d.size() == 0)
            ResetEvent(Has);
        return sz;
    }


    void Clear()
    {
        REBUFFERLOCK l(m);
        d.clear();
        ResetEvent(Has);
    }
};

template <typename T = float>
class READYBUFF
{
public:

    std::vector<T> g;

    void Add(T* d, size_t sz)
    {
        auto t = g.size();
        g.resize(t + sz);
        memcpy(g.data() + t, d, sz * sizeof(T));
    }

    bool Next(T* d, size_t sz)
    {
        if (g.empty())
            return false;
        if (!sz)
            return false;
        // If we don't have enough, the rest is silence
        size_t n = std::min(sz, g.size());
        memcpy(d, g.data(), n * sizeof(T));
        if (n < sz)
            memset(d + n, 0, (sz - n) * sizeof(T));
        g.erase(g.begin(), g.begin() + n);
        return true;
    }

};


inline HRESULT MFTrs(DWORD, DWORD iid, DWORD ood, CComPtr<IMFTransform> trs, CComPtr<IMFSample> s, IMFSample** sx)
{
    if (!trs)
        return E_FAIL;
    auto hr = s ? trs->ProcessInput(iid, s, 0) : S_OK;
    if (SUCCEEDED(hr) || hr == 0xC00D36B5)
    {
        bool FX = false;
        if (hr == 0xC00D36B5)
            FX = true;

        MFT_INPUT_STREAM_INFO six = {};
        trs->GetInputStreamInfo(iid, &six);

        MFT_OUTPUT_STREAM_INFO si = {};
        CComPtr<IMFMediaBuffer> bb;
        if (si.cbSize == 0)
            trs->GetOutputStreamInfo(ood, &si);
        CComPtr<IMFSample> pSample2;
        if ((si.dwFlags & MFT_OUTPUT_STREAM_PROVIDES_SAMPLES) == 0)
        {
            if (si.cbSize == 0)
            {
                return E_FAIL;
            }
            MFCreateSample(&pSample2);
            MFCreateMemoryBuffer(si.cbSize, &bb);
            pSample2->AddBuffer(bb);
        }

        MFT_OUTPUT_DATA_BUFFER db = { 0 };
        db.dwStreamID = ood;
        db.pSample = pSample2;
        if (si.dwFlags & MFT_OUTPUT_STREAM_PROVIDES_SAMPLES)
            db.pSample = 0;

        DWORD st = 0;
        hr = trs->ProcessOutput(0, 1, &db, &st);
        if (hr == 0xC00D6D72 && FX)
        {
            hr = trs->ProcessInput(iid, s, 0);
            hr = trs->ProcessOutput(0, 1, &db, &st);
        }
        if (FAILED(hr))
            return hr;
        if (db.pEvents)
            db.pEvents->Release();
        if (!db.pSample)
            return E_FAIL;
        if (sx)
        {
            *sx = db.pSample;
            if ((si.dwFlags & MFT_OUTPUT_STREAM_PROVIDES_SAMPLES) == 0)
                (*sx)->AddRef();

        }
        return S_OK;
    }
    return hr;
}

struct VISTAMIXER
{
    std::wstring id; // id
    std::wstring name; // friendly
    DWORD st = 0; // state
    bool CanCapture = 0;
    bool CanPlay = 0;
    int Mode = 0; // 0 none, 1 shared, 2 exclusive

    std::map<AUDCLNT_SHAREMODE, std::map<int, WAVEFORMATEXTENSIBLE>> maps;

    int NumChannels(AUDCLNT_SHAREMODE s)
    {
        auto mo = maps.find(s);
        if (mo == maps.end())
            return 0;
        if (mo->second.empty())
            return 0;
        return mo->second.begin()->second.Format.nChannels;
    }
    void test(CComPtr<IAudioClient> ac, bool AllShared)
    {
        if (ac == 0)
        {
            CComPtr<IMMDeviceEnumerator> deviceEnumerator = 0;
            auto hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), NULL, CLSCTX_INPROC_SERVER, __uuidof(IMMDeviceEnumerator), (LPVOID*)&deviceEnumerator);
            if (!deviceEnumerator)
                return;

            CComPtr<IMMDevice> d;
            deviceEnumerator->GetDevice(id.c_str(), &d);
            if (!d)
                return;
            hr = d->Activate(__uuidof(IAudioClient), CLSCTX_INPROC_SERVER, NULL, (LPVOID*)&ac);
            if (!ac)
                return;
        }

        // Mix format
        WAVEFORMATEXTENSIBLE* ext = 0;
        ac->GetMixFormat((WAVEFORMATEX**)&ext);
        if (!ext)
            return;

        // It can be a plain WAVEFORMATEX, so copy only what is there
        WAVEFORMATEXTENSIBLE wfx = {};
        memcpy(&wfx, ext, std::min(sizeof(wfx), sizeof(WAVEFORMATEX) + ext->Format.cbSize));
        CoTaskMemFree(ext);
        const WAVEFORMATEXTENSIBLE mix = wfx;
        maps[AUDCLNT_SHAREMODE_SHARED][mix.Format.nSamplesPerSec] = mix;

        if (AllShared)
        {
            for (DWORD sr : { 22050, 44100, 48000, 88200, 96000, 192000 })
            {
                if (mix.Format.nSamplesPerSec != sr)
                {
                    auto wfx2 = mix;
                    wfx2.Format.nSamplesPerSec = sr;
                    wfx2.Format.nAvgBytesPerSec = sr * wfx2.Format.nBlockAlign;
                    maps[AUDCLNT_SHAREMODE_SHARED][sr] = wfx2;
                }
            }
        }

        // And the exclusives
        wfx.Format.wFormatTag = WAVE_FORMAT_PCM;
        wfx.Format.cbSize = 0;
        wfx.Format.wBitsPerSample = 16;
        wfx.Format.nBlockAlign = wfx.Format.nChannels * wfx.Format.wBitsPerSample / 8;
        for (auto sr : { 22050,44100,48000,88200,96000,192000 })
        {
            wfx.Format.nSamplesPerSec = sr;
            wfx.Format.nAvgBytesPerSec = wfx.Format.nSamplesPerSec * wfx.Format.nBlockAlign;
            auto hr = ac->IsFormatSupported(AUDCLNT_SHAREMODE_EXCLUSIVE, (WAVEFORMATEX*)&wfx, 0);
            if (hr == S_OK)
                maps[AUDCLNT_SHAREMODE_EXCLUSIVE][wfx.Format.nSamplesPerSec] = wfx;
        }
    }

    bool CanSR(AUDCLNT_SHAREMODE sm, std::vector<std::tuple<int, bool, int>>& sampleRates)
    {
        auto mo = maps.find(sm);
        if (mo == maps.end())
            return false;
        if (mo->second.empty())
            return false;
        for (auto& s : sampleRates)
        {
            int sr = std::get<0>(s);
            auto m2 = mo->second.find(sr);
            if (m2 == mo->second.end())
            {
                std::get<1>(s) = 0;
                std::get<2>(s) = 0;
                if (sm == AUDCLNT_SHAREMODE_SHARED)
                {
                    std::get<1>(s) = 1;
                    std::get<2>(s) = mo->second.begin()->second.Format.nChannels;
                }
                continue;
            }
            std::get<1>(s) = 1;
            std::get<2>(s) = m2->second.Format.nChannels;
        }
        return true;
    }

};


DEFINE_PROPERTYKEY(PKEY_Device_FriendlyName, 0xa45c254e, 0xdf1c, 0x4efd, 0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0, 14);    // DEVPROP_TYPE_STRING
inline void EnumVistaMixers(std::vector<VISTAMIXER>& vistamixers)
{
    vistamixers.clear();

    // Windows Vista+ Mixers as well
    CComPtr<IMMDeviceEnumerator> deviceEnumerator = 0;
    CoCreateInstance(__uuidof(MMDeviceEnumerator), NULL, CLSCTX_INPROC_SERVER, __uuidof(IMMDeviceEnumerator), (LPVOID*)&deviceEnumerator);
    if (deviceEnumerator)
    {
        CComPtr <IMMDeviceCollection> e = 0;

        // Capture
        deviceEnumerator->EnumAudioEndpoints(eCapture, DEVICE_STATEMASK_ALL, &e);
        if (e)
        {
            UINT c = 0;
            e->GetCount(&c);
            for (unsigned int i = 0; i < c; i++)
            {
                CComPtr<IMMDevice> d = 0;
                e->Item(i, &d);
                if (d)
                {
                    VISTAMIXER vm;
                    LPWSTR id = 0;
                    d->GetId(&id);
                    if (id)
                    {
                        vm.id = id;
                        CoTaskMemFree(id);
                    }
                    d->GetState(&vm.st);

                    CComPtr <IPropertyStore> st = 0;
                    d->OpenPropertyStore(STGM_READ, &st);
                    if (st)
                    {
                        PROPVARIANT pv;
                        PropVariantInit(&pv);
                        st->GetValue(PKEY_Device_FriendlyName, &pv);
                        if (pv.pwszVal)
                            vm.name = pv.pwszVal;
                        else
                            vm.name = L"Record Device";
                        PropVariantClear(&pv);
                    }

                    vm.CanCapture = true;
                    vm.CanPlay = false;
                    CComPtr<IAudioClient> ac = 0;
                    d->Activate(__uuidof(IAudioClient), CLSCTX_ALL, 0, (void**)&ac);
                    if (ac)
                    {
                        vm.test(ac, 0);
                        ac.Release();
                        vm.Mode = 0;
                        vistamixers.push_back(vm);
                    }
                }
            }
        }

        // Render
        e.Release();
        deviceEnumerator->EnumAudioEndpoints(eRender, DEVICE_STATEMASK_ALL, &e);
        if (e)
        {
            UINT c = 0;
            e->GetCount(&c);
            for (unsigned int i = 0; i < c; i++)
            {
                CComPtr<IMMDevice> d = 0;
                e->Item(i, &d);
                if (d)
                {
                    VISTAMIXER vm;
                    LPWSTR id = 0;
                    d->GetId(&id);
                    if (id)
                    {
                        vm.id = id;
                        CoTaskMemFree(id);
                    }
                    d->GetState(&vm.st);

                    CComPtr <IPropertyStore> st = 0;
                    d->OpenPropertyStore(STGM_READ, &st);
                    if (st)
                    {
                        PROPVARIANT pv;
                        PropVariantInit(&pv);
                        st->GetValue(PKEY_Device_FriendlyName, &pv);
                        if (pv.pwszVal)
                            vm.name = pv.pwszVal;
                        else
                            vm.name = L"Playback Device";
                        PropVariantClear(&pv);
                    }

                    vm.CanCapture = false;
                    vm.CanPlay = true;
                    CComPtr<IAudioClient> ac = 0;
                    d->Activate(__uuidof(IAudioClient), CLSCTX_ALL, 0, (void**)&ac);
                    if (ac)
                    {
                        vm.test(ac, 0);
                        ac.Release();
                        vm.Mode = 0;
                        vistamixers.push_back(vm);
                    }
                    d.Release();
                }
            }
        }

    }




}





#endif

// [HDR-begin]
// Colors of the HDR desktop. Windows composes it in scRGB: linear, BT.709 primaries, 1.0 = 80 nits
struct HDRCOLOR
{
    static constexpr int PQLow = (127 - 26) << 10; // The PQ table is indexed from the top bits of the float, 2^-26 to 2^7
    static constexpr int PQSize = 33 << 10;

    std::vector<float> h2f; // half -> linear
    std::vector<float> pq;  // linear scRGB -> PQ signal, 0 to 1
    std::vector<BYTE> h2s;  // half -> 8-bit sRGB, for this SDR white
    unsigned short s2h[256] = {}; // 8-bit sRGB -> half, for this SDR white
    float White = 0;

    static float HalfToFloat(unsigned short h)
    {
        const int e = (h >> 10) & 31;
        const int m = h & 1023;
        float f = 0;
        if (e == 31)
            f = m ? 0.0f : 65504.0f; // NaN is black, infinite is the maximum
        else if (e == 0)
            f = ldexpf((float)m, -24);
        else
            f = ldexpf((float)(m + 1024), e - 25);
        return (h & 0x8000) ? -f : f;
    }

    static unsigned short FloatToHalf(float f)
    {
        // Only positive values are needed here
        if (!(f > 0))
            return 0;
        if (f >= 65504.0f)
            return 0x7BFF;
        int e = 0;
        frexpf(f, &e); // f = 0.5..1 * 2^e
        if (e < -13)
            return (unsigned short)(ldexpf(f, 24) + 0.5f); // Denormal
        // If the rounding overflows the mantissa, it correctly goes to the next exponent
        return (unsigned short)(((e + 14) << 10) + (int)(ldexpf(f, 11 - e) + 0.5f) - 1024);
    }

    static float PQ(float nits)
    {
        const double y = pow(std::max(0.0, std::min(1.0, nits / 10000.0)), 0.1593017578125);
        return (float)pow((0.8359375 + 18.8515625 * y) / (1.0 + 18.6875 * y), 78.84375);
    }
    static float ToSRGB(float l)
    {
        if (l <= 0)
            return 0;
        if (l >= 1)
            return 1;
        return l <= 0.0031308f ? l * 12.92f : 1.055f * powf(l, 1 / 2.4f) - 0.055f;
    }
    static float FromSRGB(float s)
    {
        return s <= 0.04045f ? s / 12.92f : powf((s + 0.055f) / 1.055f, 2.4f);
    }

    // white: the scRGB value of SDR white, for example 2.5 for 200 nits
    void Init(float white)
    {
        if (h2f.empty())
        {
            h2f.resize(65536);
            for (int i = 0; i < 65536; i++)
                h2f[i] = HalfToFloat((unsigned short)i);
            pq.resize(PQSize);
            for (int i = 0; i < PQSize; i++)
                pq[i] = PQ(80.0f * ldexpf(1.0f + ((i & 1023) + 0.5f) / 1024.0f, (i >> 10) - 26));
            pq[0] = 0;
        }
        if (white == White)
            return;
        White = white;
        h2s.resize(65536);
        for (int i = 0; i < 65536; i++)
            h2s[i] = (BYTE)(ToSRGB(h2f[i] / white) * 255.0f + 0.5f);
        for (int i = 0; i < 256; i++)
            s2h[i] = FloatToHalf(FromSRGB(i / 255.0f) * white);
    }

    float PQOf(float v) const
    {
        int b = 0;
        memcpy(&b, &v, 4);
        const int i = (b >> 13) - PQLow; // Negative values give negative i
        if (i < 0)
            return 0;
        return pq[i < PQSize ? i : PQSize - 1];
    }

    // One scRGB pixel to BT.2020 PQ
    void Pixel(const unsigned short* s, float* o) const
    {
        const float r = h2f[s[0]], g = h2f[s[1]], b = h2f[s[2]];
        o[0] = PQOf(0.627404f * r + 0.329283f * g + 0.043313f * b);
        o[1] = PQOf(0.069097f * r + 0.919540f * g + 0.011362f * b);
        o[2] = PQOf(0.016391f * r + 0.088013f * g + 0.895595f * b);
    }

    // Calls f(first row, last row) in many threads. The bands have an even number of rows
    template <typename F> static void Bands(int h, F f)
    {
        const int B = 32;
        concurrency::parallel_for(0, (h + B - 1) / B, [&](int i)
            {
                f(i * B, std::min(h, (i + 1) * B));
            });
    }

    // HDR10, R in the low bits (DXGI R10G10B10A2, Nvidia ABGR10)
    void ToRGB10(const BYTE* src, int w, int h, DWORD* dst, bool flip) const
    {
        Bands(h, [&](int y0, int y1)
            {
                for (int y = y0; y < y1; y++)
                {
                    auto s = (const unsigned short*)(src + (size_t)(flip ? h - 1 - y : y) * w * 8);
                    DWORD* d = dst + (size_t)y * w;
                    for (int x = 0; x < w; x++, s += 4)
                    {
                        float o[3];
                        Pixel(s, o);
                        d[x] = (DWORD)(o[0] * 1023.0f + 0.5f) | ((DWORD)(o[1] * 1023.0f + 0.5f) << 10) | ((DWORD)(o[2] * 1023.0f + 0.5f) << 20) | 0xC0000000;
                    }
                }
            });
    }

    // HDR10, 4:2:0 limited range, top-down, from a bottom-up image. Even sizes only
    void ToP010(const BYTE* src, int w, int h, BYTE* dst) const
    {
        unsigned short* Y = (unsigned short*)dst;
        unsigned short* UV = Y + (size_t)w * h;
        Bands(h, [&](int y0, int y1)
            {
                for (int y = y0; y + 1 < y1; y += 2)
                {
                    const unsigned short* s[2] = {
                        (const unsigned short*)(src + (size_t)(h - 1 - y) * w * 8),
                        (const unsigned short*)(src + (size_t)(h - 2 - y) * w * 8) };
                    unsigned short* d[2] = { Y + (size_t)y * w, Y + (size_t)(y + 1) * w };
                    unsigned short* uv = UV + (size_t)(y / 2) * w;
                    for (int x = 0; x + 1 < w; x += 2)
                    {
                        float sr = 0, sb = 0, sy = 0;
                        for (int j = 0; j < 2; j++)
                        {
                            for (int i = 0; i < 2; i++)
                            {
                                float o[3];
                                Pixel(s[j] + (size_t)(x + i) * 4, o);
                                const float l = 0.2627f * o[0] + 0.6780f * o[1] + 0.0593f * o[2];
                                d[j][x + i] = (unsigned short)((int)(64.5f + 876.0f * l) << 6);
                                sr += o[0];
                                sb += o[2];
                                sy += l;
                            }
                        }
                        uv[x] = (unsigned short)((int)(512.5f + 896.0f * (sb - sy) / 4 / 1.8814f) << 6);
                        uv[x + 1] = (unsigned short)((int)(512.5f + 896.0f * (sr - sy) / 4 / 1.4746f) << 6);
                    }
                }
            });
    }

    // SDR colors stay as they are in an SDR monitor, whatever is brighter than SDR white is clipped
    void ToBGRA(const BYTE* src, int w, int h, BYTE* dst) const
    {
        Bands(h, [&](int y0, int y1)
            {
                auto s = (const unsigned short*)(src + (size_t)y0 * w * 8);
                DWORD* d = (DWORD*)dst + (size_t)y0 * w;
                const size_t n = (size_t)(y1 - y0) * w;
                for (size_t i = 0; i < n; i++, s += 4)
                    d[i] = h2s[s[2]] | ((DWORD)h2s[s[1]] << 8) | ((DWORD)h2s[s[0]] << 16) | 0xFF000000;
            });
    }

    void FromBGRA(const BYTE* src, int w, int h, BYTE* dst) const
    {
        Bands(h, [&](int y0, int y1)
            {
                const BYTE* s = src + (size_t)y0 * w * 4;
                unsigned short* d = (unsigned short*)dst + (size_t)y0 * w * 4;
                const size_t n = (size_t)(y1 - y0) * w;
                for (size_t i = 0; i < n; i++, s += 4, d += 4)
                {
                    d[0] = s2h[s[2]];
                    d[1] = s2h[s[1]];
                    d[2] = s2h[s[0]];
                    d[3] = 0x3C00; // 1.0
                }
            });
    }

    // Puts a cursor's pixel over an scRGB pixel. k and w are how the cursor looks over black and over white,
    // so transparency and inversion (as in the text cursor) are both there
    void Cursor(unsigned short* px, DWORD k, DWORD w) const
    {
        if ((k & 0xFFFFFF) == 0 && (w & 0xFFFFFF) == 0xFFFFFF)
            return; // Transparent, the HDR pixel must not change
        for (int c = 0; c < 3; c++)
        {
            const int shift = 16 - c * 8; // px is RGBA, the DIB is BGRA
            const float a = (float)((k >> shift) & 255);
            const float b = (float)((w >> shift) & 255);
            const float under = ToSRGB(h2f[px[c]] / White);
            const float v = std::max(0.0f, std::min(1.0f, (a + (b - a) * under) / 255.0f));
            px[c] = FloatToHalf(FromSRGB(v) * White);
        }
    }
};
// [HDR-end]

// DuplicateOutput1 fails if the thread is not per monitor DPI aware (V2)
struct DPIAWARETHREAD
{
    typedef HANDLE(WINAPI* SETCONTEXT)(HANDLE);
    SETCONTEXT f = 0;
    HANDLE old = 0;
    DPIAWARETHREAD()
    {
        auto u = GetModuleHandleW(L"user32.dll");
        if (u)
            f = (SETCONTEXT)(void*)GetProcAddress(u, "SetThreadDpiAwarenessContext"); // Windows 10 1607+
        if (f)
            old = f((HANDLE)(LONG_PTR)-4); // DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2
    }
    ~DPIAWARETHREAD()
    {
        if (f && old)
            f(old);
    }
    DPIAWARETHREAD(const DPIAWARETHREAD&) = delete;
    DPIAWARETHREAD& operator =(const DPIAWARETHREAD&) = delete;
};

class CAPTURE
{
public:

    DXGI_FORMAT InHDR = DXGI_FORMAT_UNKNOWN; // What buf has: DXGI_FORMAT_R16G16B16A16_FLOAT, or DXGI_FORMAT_UNKNOWN for 8-bit BGRA
    int ConvertHDR = 2; // 0 no convert, 1 convert, 2 convert and go updown
    int Target = 0; // What buf must have: 0 depends on the monitor, 1 always 8-bit BGRA, 2 always FP16. Set it before Prepare()

    std::vector<BYTE> buf; // Last captured image, bottom-up, no padding
    std::vector<BYTE> raw; // The same before the conversion, when the monitor gives something else than what buf must have
    HDRCOLOR color;
    CComPtr<ID3D11Device> device;
    CComPtr<ID3D11DeviceContext> context;
    CComPtr<IDXGIOutputDuplication> lDeskDupl;
    CComPtr<ID3D11Texture2D> lDestImage; // CPU access texture, created when the first frame arrives
    DXGI_OUTDUPL_DESC lOutputDuplDesc = {};
    RECT DesktopRect = {}; // Where this output is in the virtual desktop

    HRESULT CreateDirect3DDevice(IDXGIAdapter1* g)
    {
        lDeskDupl = 0;
        lDestImage = 0;
        context = 0;
        device = 0;

        // Feature levels supported
        D3D_FEATURE_LEVEL FeatureLevels[] =
        {
            D3D_FEATURE_LEVEL_11_0,
            D3D_FEATURE_LEVEL_10_1,
            D3D_FEATURE_LEVEL_10_0,
            D3D_FEATURE_LEVEL_9_3,
            D3D_FEATURE_LEVEL_9_2,
            D3D_FEATURE_LEVEL_9_1
        };
        D3D_FEATURE_LEVEL FeatureLevel;

        // With an explicit adapter the driver type must be UNKNOWN, anything else is E_INVALIDARG
        std::vector<D3D_DRIVER_TYPE> DriverTypes;
        if (g)
            DriverTypes = { D3D_DRIVER_TYPE_UNKNOWN };
        else
            DriverTypes = { D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP, D3D_DRIVER_TYPE_REFERENCE };

        HRESULT hr = E_FAIL;
        for (auto dt : DriverTypes)
        {
            // VIDEO_SUPPORT is not available in all drivers, so try without it as well
            for (UINT flags : { (UINT)D3D11_CREATE_DEVICE_VIDEO_SUPPORT, (UINT)0 })
            {
                context = 0;
                device = 0;
                hr = D3D11CreateDevice(g, dt, nullptr, flags, FeatureLevels, ARRAYSIZE(FeatureLevels),
                    D3D11_SDK_VERSION, &device, &FeatureLevel, &context);
                if (SUCCEEDED(hr))
                    return S_OK;
            }
        }
        return hr;
    }

    static void GetAdapters(std::vector<CComPtr<IDXGIAdapter1>>& a)
    {
        CComPtr<IDXGIFactory1> df;
        CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)&df);
        a.clear();
        if (!df)
            return;
        int L = 0;
        for (;;)
        {
            CComPtr<IDXGIAdapter1> lDxgiAdapter;
            df->EnumAdapters1(L, &lDxgiAdapter);
            if (!lDxgiAdapter)
                break;
            L++;
            a.push_back(lDxgiAdapter);
        }
        return;
    }

    // Is this output (\\.\DISPLAYn) in HDR now? With a new factory, because an old one doesn't see that HDR was turned on or off
    static bool IsHDROutput(const wchar_t* DeviceName)
    {
        std::vector<CComPtr<IDXGIAdapter1>> a;
        GetAdapters(a);
        for (auto& ad : a)
        {
            for (UINT i = 0;; i++)
            {
                CComPtr<IDXGIOutput> o;
                ad->EnumOutputs(i, &o);
                if (!o)
                    break;
                CComPtr<IDXGIOutput6> o6;
                o6 = o;
                DXGI_OUTPUT_DESC1 od = {};
                if (o6 && SUCCEEDED(o6->GetDesc1(&od)) && wcscmp(od.DeviceName, DeviceName) == 0)
                    return od.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
            }
        }
        return false;
    }

    // How bright is SDR white in this HDR output, in scRGB (1.0 = 80 nits). It's the "SDR content brightness" of Windows settings
    static float GetSdrWhite(const wchar_t* DeviceName)
    {
        const float def = 2.5f;
        UINT32 np = 0, nm = 0;
        if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &np, &nm) != ERROR_SUCCESS || !np || !nm)
            return def;
        std::vector<DISPLAYCONFIG_PATH_INFO> p(np);
        std::vector<DISPLAYCONFIG_MODE_INFO> m(nm);
        if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &np, p.data(), &nm, m.data(), 0) != ERROR_SUCCESS)
            return def;
        for (UINT32 i = 0; i < np; i++)
        {
            DISPLAYCONFIG_SOURCE_DEVICE_NAME n = {};
            n.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
            n.header.size = sizeof(n);
            n.header.adapterId = p[i].sourceInfo.adapterId;
            n.header.id = p[i].sourceInfo.id;
            if (DisplayConfigGetDeviceInfo(&n.header) != ERROR_SUCCESS || wcscmp(n.viewGdiDeviceName, DeviceName) != 0)
                continue;
            DISPLAYCONFIG_SDR_WHITE_LEVEL w = {};
            w.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL;
            w.header.size = sizeof(w);
            w.header.adapterId = p[i].targetInfo.adapterId;
            w.header.id = p[i].targetInfo.id;
            if (DisplayConfigGetDeviceInfo(&w.header) == ERROR_SUCCESS && w.SDRWhiteLevel)
                return w.SDRWhiteLevel / 1000.0f;
        }
        return def;
    }

    // Finds the output of our adapter that shows this monitor, -1 if there isn't one
    int FindOutput(HMONITOR mon)
    {
        CComPtr<IDXGIDevice> lDxgiDevice;
        lDxgiDevice = device;
        if (!lDxgiDevice)
            return -1;
        CComPtr<IDXGIAdapter> lDxgiAdapter;
        lDxgiDevice->GetParent(__uuidof(IDXGIAdapter), reinterpret_cast<void**>(&lDxgiAdapter));
        if (!lDxgiAdapter)
            return -1;
        for (UINT i = 0;; i++)
        {
            CComPtr<IDXGIOutput> o;
            lDxgiAdapter->EnumOutputs(i, &o);
            if (!o)
                return -1;
            DXGI_OUTPUT_DESC od = {};
            if (SUCCEEDED(o->GetDesc(&od)) && od.Monitor == mon)
                return (int)i;
        }
    }

    bool Prepare(UINT Output = 0)
    {
        lDeskDupl = 0;
        lDestImage = 0;

        // Get DXGI device
        CComPtr<IDXGIDevice> lDxgiDevice;
        lDxgiDevice = device;
        if (!lDxgiDevice)
            return 0;

        // Get DXGI adapter
        CComPtr<IDXGIAdapter> lDxgiAdapter;
        auto hr = lDxgiDevice->GetParent(__uuidof(IDXGIAdapter), reinterpret_cast<void**>(&lDxgiAdapter));
        if (FAILED(hr))
            return 0;

        // Get output
        CComPtr<IDXGIOutput> lDxgiOutput;
        hr = lDxgiAdapter->EnumOutputs(Output, &lDxgiOutput);
        if (FAILED(hr))
            return 0;

        DXGI_OUTPUT_DESC lOutputDesc = {};
        hr = lDxgiOutput->GetDesc(&lOutputDesc);
        if (FAILED(hr))
            return 0;

        // QI for Output 1
        CComPtr<IDXGIOutput1> lDxgiOutput1;
        lDxgiOutput1 = lDxgiOutput;
        if (!lDxgiOutput1)
            return 0;

        // Create desktop duplication
        // DuplicateOutput always gives 8-bit images, in HDR we need DuplicateOutput1
        float white = 2.5f;
        bool HDRImages = false;
        if (IsHDROutput(lOutputDesc.DeviceName))
        {
            white = GetSdrWhite(lOutputDesc.DeviceName);
            CComPtr<IDXGIOutput5> lDxgiOutput5;
            lDxgiOutput5 = lDxgiOutput;
            if (lDxgiOutput5)
            {
                DPIAWARETHREAD dpi;
                const DXGI_FORMAT formats[] = { DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_B8G8R8A8_UNORM };
                hr = lDxgiOutput5->DuplicateOutput1(device, 0, ARRAYSIZE(formats), formats, &lDeskDupl);
                if (FAILED(hr))
                    lDeskDupl = 0;
                HDRImages = lDeskDupl != 0;
            }
        }
        if (!lDeskDupl)
            hr = lDxgiOutput1->DuplicateOutput(device, &lDeskDupl);
        if (FAILED(hr) || !lDeskDupl)
        {
            lDeskDupl = 0;
            return 0;
        }

        lDeskDupl->GetDesc(&lOutputDuplDesc);
        DesktopRect = lOutputDesc.DesktopCoordinates;
        color.Init(white);

        // Not from ModeDesc.Format, that is the monitor's format and not the format of the images that we get
        InHDR = DXGI_FORMAT_UNKNOWN;
        if (Target == 2 || (Target == 0 && HDRImages))
            InHDR = DXGI_FORMAT_R16G16B16A16_FLOAT;
        return 1;
    }

    // Copies rectangle rc (in desktop pixels of this output) to a packed bottom-up image.
    // tw,th are the texture's sizes; in a rotated monitor the texture is not rotated, so we do it here.
    // Whatever of rc is outside the texture becomes black.
    // [CopyImage-begin]
    static void CopyImage(const BYTE* src, size_t pitch, int tw, int th, int rotation, int bpp, const RECT& rc, BYTE* dst)
    {
        const int W = rc.right - rc.left;
        const int H = rc.bottom - rc.top;
        const size_t dpitch = (size_t)W * bpp;
        const bool swapped = rotation == 2 || rotation == 4; // DXGI_MODE_ROTATION_ROTATE90, 270
        const int dw = swapped ? th : tw;
        const int dh = swapped ? tw : th;

        const int x0 = std::max<int>(rc.left, 0);
        const int x1 = std::min<int>(rc.right, dw);
        for (int y = 0; y < H; y++)
        {
            BYTE* d = dst + (size_t)(H - 1 - y) * dpitch;
            const int dy = rc.top + y;
            if (dy < 0 || dy >= dh || x1 <= x0)
            {
                memset(d, 0, dpitch);
                continue;
            }
            const size_t before = (size_t)(x0 - rc.left) * bpp;
            const size_t used = (size_t)(x1 - x0) * bpp;
            if (before)
                memset(d, 0, before);
            if (before + used < dpitch)
                memset(d + before + used, 0, dpitch - before - used);
            d += before;

            if (rotation <= 1) // UNSPECIFIED, IDENTITY
            {
                memcpy(d, src + (size_t)dy * pitch + (size_t)x0 * bpp, used);
                continue;
            }

            // Start in the source, and how to move in it when we go one pixel right
            int sx = 0, sy = 0;
            ptrdiff_t step = 0;
            if (rotation == 2) // 90
            {
                sx = dy;
                sy = th - 1 - x0;
                step = -(ptrdiff_t)pitch;
            }
            else if (rotation == 3) // 180
            {
                sx = tw - 1 - x0;
                sy = th - 1 - dy;
                step = -(ptrdiff_t)bpp;
            }
            else // 270
            {
                sx = tw - 1 - dy;
                sy = x0;
                step = (ptrdiff_t)pitch;
            }
            const BYTE* s = src + (size_t)sy * pitch + (size_t)sx * bpp;
            const int n = x1 - x0;
            for (int i = 0; i < n; i++)
                memcpy(d + (size_t)i * bpp, s + i * step, bpp);
        }
    }
    // [CopyImage-end]

    // Draws the mouse cursor directly to buf (32-bit or FP16, bottom-up)
    void DrawCursor(const RECT& rc)
    {
        CURSORINFO ci = {};
        ci.cbSize = sizeof(ci);
        if (!GetCursorInfo(&ci) || (ci.flags & CURSOR_SHOWING) == 0 || !ci.hCursor)
            return;

        // Hotspot and size
        ICONINFO ii = {};
        if (!GetIconInfo(ci.hCursor, &ii))
            return;
        BITMAP bm = {};
        GetObject(ii.hbmColor ? ii.hbmColor : ii.hbmMask, sizeof(bm), &bm);
        const int cw = bm.bmWidth;
        const int ch = ii.hbmColor ? bm.bmHeight : bm.bmHeight / 2; // monochrome: AND and XOR masks together
        if (ii.hbmColor)
            DeleteObject(ii.hbmColor);
        if (ii.hbmMask)
            DeleteObject(ii.hbmMask);
        if (cw <= 0 || ch <= 0)
            return;

        const int W = rc.right - rc.left;
        const int H = rc.bottom - rc.top;
        const int px = ci.ptScreenPos.x - (int)ii.xHotspot - DesktopRect.left - rc.left;
        const int py = ci.ptScreenPos.y - (int)ii.yHotspot - DesktopRect.top - rc.top;
        const int x0 = std::max(px, 0);
        const int x1 = std::min(px + cw, W);
        const int y0 = std::max(py, 0);
        const int y1 = std::min(py + ch, H);
        if (x0 >= x1 || y0 >= y1)
            return;

        // A small DIB: take the background, draw the cursor, put it back
        BITMAPINFO bi = {};
        bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
        bi.bmiHeader.biWidth = cw;
        bi.bmiHeader.biHeight = ch; // bottom-up, like buf
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;
        void* bits = 0;
        HDC dc = CreateCompatibleDC(0);
        if (!dc)
            return;
        HBITMAP hb = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, 0, 0);
        if (hb && bits)
        {
            auto old = SelectObject(dc, hb);
            DWORD* c = (DWORD*)bits;
            if (InHDR == DXGI_FORMAT_R16G16B16A16_FLOAT)
            {
                // GDI can't draw in FP16, so see how the cursor is over black and over white and calculate it
                const size_t n = (size_t)cw * ch;
                memset(bits, 0, n * sizeof(DWORD));
                DrawIconEx(dc, 0, 0, ci.hCursor, cw, ch, 0, 0, DI_NORMAL);
                GdiFlush();
                std::vector<DWORD> black(c, c + n);
                memset(bits, 0xFF, n * sizeof(DWORD));
                DrawIconEx(dc, 0, 0, ci.hCursor, cw, ch, 0, 0, DI_NORMAL);
                GdiFlush();
                for (int y = y0; y < y1; y++)
                {
                    const size_t o = (size_t)(ch - 1 - (y - py)) * cw + (x0 - px);
                    unsigned short* d = (unsigned short*)buf.data() + ((size_t)(H - 1 - y) * W + x0) * 4;
                    for (int x = 0; x < x1 - x0; x++)
                        color.Cursor(d + (size_t)x * 4, black[o + x], c[o + x]);
                }
                SelectObject(dc, old);
                DeleteObject(hb);
                DeleteDC(dc);
                return;
            }
            DWORD* b = (DWORD*)buf.data();
            for (int y = y0; y < y1; y++)
                memcpy(c + (size_t)(ch - 1 - (y - py)) * cw + (x0 - px), b + (size_t)(H - 1 - y) * W + x0, (x1 - x0) * sizeof(DWORD));

            DrawIconEx(dc, 0, 0, ci.hCursor, cw, ch, 0, 0, DI_NORMAL);
            GdiFlush();

            for (int y = y0; y < y1; y++)
            {
                const DWORD* s = c + (size_t)(ch - 1 - (y - py)) * cw + (x0 - px);
                DWORD* d = b + (size_t)(H - 1 - y) * W + x0;
                for (int x = 0; x < x1 - x0; x++)
                    d[x] = (d[x] & 0xFF000000) | (s[x] & 0x00FFFFFF); // GDI destroys alpha
            }
            SelectObject(dc, old);
        }
        if (hb)
            DeleteObject(hb);
        DeleteDC(dc);
    }

    // Copies the acquired frame to buf, and converts it if the monitor gives something else than what buf must have
    bool Get(IDXGIResource* lDesktopResource, bool Curs, RECT* rcx = 0)
    {
        if (!lDesktopResource)
            return 0;
        CComPtr<ID3D11Texture2D> lAcquiredDesktopImage;
        lDesktopResource->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&lAcquiredDesktopImage);
        if (!lAcquiredDesktopImage)
            return 0;

        // The texture says the truth about format and size. ModeDesc describes the monitor's mode,
        // which is different in rotated or 10-bit monitors
        D3D11_TEXTURE2D_DESC td = {};
        lAcquiredDesktopImage->GetDesc(&td);
        const bool srcHDR = td.Format == DXGI_FORMAT_R16G16B16A16_FLOAT;
        const bool dstHDR = InHDR == DXGI_FORMAT_R16G16B16A16_FLOAT;
        if (!srcHDR && td.Format != DXGI_FORMAT_B8G8R8A8_UNORM && td.Format != DXGI_FORMAT_B8G8R8A8_UNORM_SRGB
            && td.Format != DXGI_FORMAT_B8G8R8A8_TYPELESS && td.Format != DXGI_FORMAT_B8G8R8X8_UNORM)
            return 0;
        const int bpp = srcHDR ? 8 : 4;

        // CPU access texture
        if (lDestImage)
        {
            D3D11_TEXTURE2D_DESC d2 = {};
            lDestImage->GetDesc(&d2);
            if (d2.Width != td.Width || d2.Height != td.Height || d2.Format != td.Format)
                lDestImage = 0;
        }
        if (!lDestImage)
        {
            D3D11_TEXTURE2D_DESC desc = {};
            desc.Width = td.Width;
            desc.Height = td.Height;
            desc.Format = td.Format;
            desc.ArraySize = 1;
            desc.MipLevels = 1;
            desc.SampleDesc.Count = 1;
            desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            desc.Usage = D3D11_USAGE_STAGING;
            auto hr = device->CreateTexture2D(&desc, NULL, &lDestImage);
            if (FAILED(hr) || !lDestImage)
                return 0;
        }
        context->CopyResource(lDestImage, lAcquiredDesktopImage);

        const int rotation = (int)lOutputDuplDesc.Rotation;
        const bool swapped = rotation == DXGI_MODE_ROTATION_ROTATE90 || rotation == DXGI_MODE_ROTATION_ROTATE270;
        RECT rc = { 0, 0, (LONG)(swapped ? td.Height : td.Width), (LONG)(swapped ? td.Width : td.Height) };
        if (rcx)
            rc = *rcx;
        if (rc.right <= rc.left || rc.bottom <= rc.top)
            return 0;

        D3D11_MAPPED_SUBRESOURCE resource = {};
        auto hr = context->Map(lDestImage, 0, D3D11_MAP_READ, 0, &resource);
        if (FAILED(hr))
            return 0;
        const int W = rc.right - rc.left;
        const int H = rc.bottom - rc.top;
        auto& img = srcHDR == dstHDR ? buf : raw;
        img.resize((size_t)W * H * bpp);
        CopyImage((const BYTE*)resource.pData, resource.RowPitch, (int)td.Width, (int)td.Height, rotation, bpp, rc, img.data());
        context->Unmap(lDestImage, 0);
        if (srcHDR != dstHDR)
        {
            buf.resize((size_t)W * H * (dstHDR ? 8 : 4));
            if (dstHDR)
                color.FromBGRA(raw.data(), W, H, buf.data());
            else
                color.ToBGRA(raw.data(), W, H, buf.data());
        }

        if (Curs)
            DrawCursor(rc);
        return 1;
    }


    // WIC conversion. DesktopCapture doesn't use it: it knows nothing about PQ/BT.2020 and clips everything over 80 nits
    CComPtr<IWICImagingFactory2> wbfact;
    HRESULT Convert(void* f, int wi, int he, std::vector<DWORD>& out, GUID from = GUID_WICPixelFormat128bppPRGBAFloat)
    {
        if (!wbfact)
            CoCreateInstance(CLSID_WICImagingFactory2, 0, CLSCTX_INPROC_SERVER,
                __uuidof(IWICImagingFactory2), (void**)&wbfact);
        if (!wbfact)
            return E_FAIL;

        int multi = 4;
        if (from == GUID_WICPixelFormat128bppPRGBAFloat)
            multi = 16;
        if (from == GUID_WICPixelFormat64bppRGBAHalf)
            multi = 8;
        CComPtr<IWICBitmap> b;
        wbfact->CreateBitmapFromMemory(wi, he, from, wi * multi, wi * he * multi, (BYTE*)f, &b);
        if (!b)
            return E_FAIL;

        CComPtr<IWICFormatConverter> wf;
        wbfact->CreateFormatConverter(&wf);
        if (!wf)
            return E_FAIL;
        auto hr = wf->Initialize(b, GUID_WICPixelFormat32bppRGBA1010102, WICBitmapDitherTypeNone, 0, 0, WICBitmapPaletteTypeCustom);
        if (FAILED(hr))
            return E_FAIL;

        // Directly from the converter, no intermediate bitmap
        out.resize((size_t)wi * he);
        return wf->CopyPixels(0, wi * 4, (UINT)(out.size() * 4), (BYTE*)out.data());
    }

};


struct DESKTOPCAPTUREPARAMS
{
    bool HasVideo = 1;
    bool HasAudio = 1;
    std::vector<std::tuple<std::wstring, std::vector<int>>> AudioFrom;
    GUID VIDEO_ENCODING_FORMAT = MFVideoFormat_H264; // H264, HEVC or AV1
    GUID AUDIO_ENCODING_FORMAT = MFAudioFormat_MP3;
    std::wstring f;
    void* cb = 0;
    std::function<HRESULT(const BYTE* d, size_t sz,void* cb)> Streamer;
    std::function<HRESULT(DXGI_FORMAT dxgi,int wi,int he,const BYTE* d, size_t sz,void* cb)> Framer;
    std::function<void(IMFAttributes* a)> PrepareAttributes;
    int fps = 25;
    int NumThreads = 0;
    int Qu = -1;
    int vbrm = 0;
    int vbrq = 0;
    int BR = 4000;
    int NCH = 2;
    int SR = 44100;
    int ABR = 192;
    bool Cursor = true;
    RECT rx = { 0,0,0,0 };
    HWND hWnd = 0;
    IDXGIAdapter1* ad = 0;
    UINT nOutput = 0;
    int ConvertHDR = 2; // 0 no convert, 1 convert, 2 convert and go updown

    unsigned long long StartMS = 0; // 0, none
    unsigned long long EndMS = 0; // 0, none
    bool MustEnd = false;
    bool Pause = false;

    // HDR monitors
    bool ToSDR = false; // false: HDR10 (always HEVC), or SDR if there is no encoder for it. true: always SDR, in VIDEO_ENCODING_FORMAT
    bool ResultHDR = false; // Out: true if what was captured is HDR
};


struct VectorStreamX2 : public IMFByteStream
{
    std::atomic<ULONG> r{ 1 };
    std::vector<char> d;
    size_t p = 0;
    std::recursive_mutex mu; // Media Foundation calls us from its own threads

    // Bytes and result of each asynchronous call, until its EndRead/EndWrite
    std::map<IMFAsyncResult*, ULONG> pending;

    HRESULT Complete(HRESULT hrOp, ULONG bytes, IMFAsyncCallback* pCallback, IUnknown* punkState)
    {
        CComPtr<IMFAsyncResult> ar;
        auto hr = MFCreateAsyncResult(0, pCallback, punkState, &ar);
        if (FAILED(hr))
            return hr;
        ar->SetStatus(hrOp);
        {
            std::lock_guard<std::recursive_mutex> l(mu);
            pending[ar] = bytes;
        }
        pCallback->Invoke(ar);
        return S_OK;
    }

    HRESULT End(IMFAsyncResult* ar, ULONG* bytes)
    {
        if (!bytes || !ar)
            return E_POINTER;
        std::lock_guard<std::recursive_mutex> l(mu);
        *bytes = 0;
        auto it = pending.find(ar);
        if (it == pending.end())
            return E_INVALIDARG;
        *bytes = it->second;
        pending.erase(it);
        return ar->GetStatus();
    }

    // IUnknown
    virtual HRESULT STDMETHODCALLTYPE QueryInterface(
        /* [in] */ REFIID riid,
        /* [iid_is][out] */ _COM_Outptr_ void __RPC_FAR* __RPC_FAR* ppvObject)
    {
        if (!ppvObject)
            return E_POINTER;
        *ppvObject = 0;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IMFByteStream))
        {
            *ppvObject = static_cast<IMFByteStream*>(this);
            r++;
            return S_OK;
        }
        return E_NOINTERFACE;
    }

    virtual ULONG STDMETHODCALLTYPE AddRef(void)
    {
        return ++r;
    }

    virtual ULONG STDMETHODCALLTYPE Release(void)
    {
        return --r;
    }

    HRESULT __stdcall  BeginRead(
        BYTE* pb,
        ULONG            cb,
        IMFAsyncCallback* pCallback,
        IUnknown* punkState
    )
    {
        ULONG pcb = 0;
        auto hr = Read(pb, cb, &pcb);
        return Complete(FAILED(hr) ? hr : S_OK, pcb, pCallback, punkState);
    }

    HRESULT __stdcall   BeginWrite(
        const BYTE* pb,
        ULONG            cb,
        IMFAsyncCallback* pCallback,
        IUnknown* punkState
    )
    {
        ULONG pcb = 0;
        auto hr = Write(pb, cb, &pcb);
        return Complete(hr, pcb, pCallback, punkState);
    }

    HRESULT __stdcall   Close(

    )
    {
        return S_OK;
    }

    HRESULT __stdcall  EndRead(
        IMFAsyncResult* ar,
        ULONG* pcbRead
    )
    {
        return End(ar, pcbRead);
    }

    HRESULT __stdcall EndWrite(
        IMFAsyncResult* ar,
        ULONG* pcbWritten
    )
    {
        return End(ar, pcbWritten);
    }

    HRESULT __stdcall  Flush()
    {
        return S_OK;
    }

    HRESULT __stdcall   GetCapabilities(
        DWORD* pdwCapabilities
    )
    {
        if (!pdwCapabilities)
            return E_POINTER;
        *pdwCapabilities = MFBYTESTREAM_IS_READABLE | MFBYTESTREAM_IS_WRITABLE | MFBYTESTREAM_IS_SEEKABLE;
        return S_OK;
    }

    HRESULT __stdcall  GetCurrentPosition(
        QWORD* pqwPosition
    )
    {
        if (!pqwPosition)
            return E_POINTER;
        std::lock_guard<std::recursive_mutex> l(mu);
        *pqwPosition = p;
        return S_OK;
    }

    HRESULT __stdcall  GetLength(
        QWORD* q
    )
    {
        if (!q)
            return E_POINTER;
        std::lock_guard<std::recursive_mutex> l(mu);
        *q = d.size();
        return S_OK;
    }

    HRESULT __stdcall  IsEndOfStream(
        BOOL* q
    )
    {
        if (!q)
            return E_POINTER;
        std::lock_guard<std::recursive_mutex> l(mu);
        *q = FALSE;
        if (p == d.size())
            *q = TRUE;
        return S_OK;
    }

    HRESULT __stdcall  Read(
        BYTE* pv,
        ULONG cb,
        ULONG* pcbRead
    )
    {
        std::lock_guard<std::recursive_mutex> l(mu);
        auto av = d.size() - p;
        if (cb < av)
            av = cb;
        memcpy(pv, d.data() + p, av);
        p += av;
        if (pcbRead)
            *pcbRead = (ULONG)av;
        if (av < cb)
            return S_FALSE;
        return S_OK;
    }

    std::function<HRESULT(const BYTE*, size_t,void* cb)> func;
    void* cbx = 0;
    HRESULT __stdcall  Write(
        const BYTE* pv,
        ULONG      cb,
        ULONG* pcbWritten
    )
    {
        std::lock_guard<std::recursive_mutex> l(mu);
        if (d.size() < (p + cb))
        {
            auto exc = (p + cb) - d.size();
            d.resize(d.size() + exc);
        }
        memcpy(d.data() + p, pv, cb);

        if (func)
        {
          auto hr = func(pv, cb,cbx);
          if (FAILED(hr))
              return hr;
        }


        p += cb;
        if (pcbWritten)
            *pcbWritten = cb;
        return S_OK;
    }

    HRESULT __stdcall  SetLength(
        QWORD qwLength
    )

    {
        std::lock_guard<std::recursive_mutex> l(mu);
        d.resize((size_t)qwLength);
        if (p >= qwLength)
            p = (size_t)qwLength;
        return S_OK;
    }
    
    HRESULT __stdcall  SetCurrentPosition(
        QWORD q
    )
    {
        std::lock_guard<std::recursive_mutex> l(mu);
        if (q > d.size())
            return E_FAIL;
        p = (size_t)q;
        return S_OK;

    }


    HRESULT __stdcall Seek(
        MFBYTESTREAM_SEEK_ORIGIN dwOrigin,
        LONGLONG                 llSeekOffset,
        DWORD                    ,
        QWORD* pqwCurrentPosition
    )
    {
        std::lock_guard<std::recursive_mutex> l(mu);
        LONGLONG np = llSeekOffset;
        if (dwOrigin == msoCurrent)
            np += (LONGLONG)p;
        if (np < 0)
            return E_INVALIDARG;
        p = std::min((size_t)np, d.size());
        if (pqwCurrentPosition)
            *pqwCurrentPosition = p;

        return S_OK;
    }


};



/*
    Returns
    0           OK
    -1 .. -13   Initialization failed
    -14         Finalize failed
    -15         Something failed while capturing. What was captured until then has been finalized
*/
inline int DesktopCapture(DESKTOPCAPTUREPARAMS& dp)
{
    using clk = std::chrono::steady_clock;
    using hns = std::chrono::duration<long long, std::ratio<1, 10000000>>; // Media Foundation units, 100ns

    HRESULT hr = S_OK;
    const int fps = std::max(1, dp.fps);
    const hns FrameDuration(10000000LL / fps);
    const DWORD msloop = std::max(1, 1000 / fps);

    struct AUDIOIN
    {
        std::wstring id;
        CComPtr<IMMDevice> d;
        CComPtr<IAudioClient> ac;
        CComPtr<IAudioClient> ac2;
        CComPtr<IAudioCaptureClient> cap;
        CComPtr<IAudioRenderClient> ren;
        WAVEFORMATEXTENSIBLE wfx = {};

        std::vector<int> chm;
        std::vector<std::vector<float>> buffer; // One for each channel in chm
        HANDLE hEv = 0;

        std::atomic<bool> Capturing{ true };
        std::atomic<bool> CaptureEnded{ false };
        std::shared_ptr<REBUFFER> AudioDataX;
        std::vector<char> PopBuffer;
        std::chrono::steady_clock::time_point LastData;
        std::thread tCapture;
        std::thread tSilence;

        ~AUDIOIN()
        {
            Stop();
        }

        void Stop()
        {
            Capturing = false;
            if (hEv)
                SetEvent(hEv);
            if (tCapture.joinable())
                tCapture.join();
            if (tSilence.joinable())
                tSilence.join();
            if (ac)
                ac->Stop();
            if (ac2)
                ac2->Stop();
            if (hEv)
                CloseHandle(hEv);
            hEv = 0;
        }

        size_t FrameBytes()
        {
            return (size_t)wfx.Format.nChannels * (wfx.Format.wBitsPerSample / 8);
        }

        size_t AvFrames()
        {
            return AudioDataX->Av() / FrameBytes();
        }

        void Discard()
        {
            // Through PopX, so the REBUFFER's event is reset too
            PopBuffer.resize(AvFrames() * FrameBytes());
            if (!PopBuffer.empty())
                AudioDataX->PopX(PopBuffer.data(), PopBuffer.size());
        }

        // Pops frames to the float buffers. What is missing becomes silence
        void Pop(size_t frames)
        {
            PopBuffer.resize(frames * FrameBytes());
            size_t got = AudioDataX->PopX(PopBuffer.data(), PopBuffer.size());
            if (got < PopBuffer.size())
                memset(PopBuffer.data() + got, 0, PopBuffer.size() - got);

            const size_t nch = wfx.Format.nChannels;
            buffer.resize(chm.size());
            for (size_t i = 0; i < chm.size(); i++)
            {
                auto& b = buffer[i];
                b.assign(frames, 0.0f);
                if (chm[i] < 0 || (size_t)chm[i] >= nch)
                    continue; // This device doesn't have this channel
                if (wfx.Format.wBitsPerSample == 16)
                {
                    const short* s = (const short*)PopBuffer.data() + chm[i];
                    for (size_t j = 0; j < frames; j++, s += nch)
                        b[j] = *s / 32768.0f;
                }
                if (wfx.Format.wBitsPerSample == 32)
                {
                    const float* s = (const float*)PopBuffer.data() + chm[i];
                    for (size_t j = 0; j < frames; j++, s += nch)
                        b[j] = *s;
                }
            }
        }

        // Loopback gives nothing when nobody plays, so we play silence
        void PlaySilence()
        {
            auto hrc = CoInitializeEx(0, COINIT_MULTITHREADED);
            UINT32 total = 0;
            ac2->GetBufferSize(&total);
            while (Capturing && total)
            {
                UINT32 padding = 0;
                if (FAILED(ac2->GetCurrentPadding(&padding)))
                    break;
                if (padding < total)
                {
                    BYTE* db = 0;
                    if (FAILED(ren->GetBuffer(total - padding, &db)))
                        break;
                    ren->ReleaseBuffer(total - padding, AUDCLNT_BUFFERFLAGS_SILENT);
                }
                Sleep(20);
            }
            if (SUCCEEDED(hrc))
                CoUninitialize();
        }

        void ThreadLoopCapture()
        {
            auto hrc = CoInitializeEx(0, COINIT_MULTITHREADED);
            std::vector<char> zeros;
            bool OK = true;
            while (Capturing && OK)
            {
                if (hEv)
                    WaitForSingleObject(hEv, 200);
                else
                    Sleep(5); // Loopback is polled

                // Take all the packets that are ready
                while (Capturing)
                {
                    UINT32 next = 0;
                    if (FAILED(cap->GetNextPacketSize(&next)))
                    {
                        OK = false; // For example, device removed
                        break;
                    }
                    if (next == 0)
                        break;

                    BYTE* pData = 0;
                    UINT32 frames = 0;
                    DWORD flags = 0;
                    auto hr = cap->GetBuffer(&pData, &frames, &flags, 0, 0);
                    if (FAILED(hr))
                    {
                        OK = false;
                        break;
                    }
                    if (frames == 0)
                        break;
                    size_t bytes = frames * FrameBytes();
                    if (flags & AUDCLNT_BUFFERFLAGS_SILENT)
                    {
                        // pData is not valid in this case
                        zeros.assign(bytes, 0);
                        AudioDataX->PushX(zeros.data(), bytes);
                    }
                    else
                        AudioDataX->PushX((const char*)pData, bytes);
                    cap->ReleaseBuffer(frames);
                }
            }
            CaptureEnded = true;
            if (SUCCEEDED(hrc))
                CoUninitialize();
        }
    };

    // The callback gets raw frames, there is no file or stream to put audio in
    if (dp.Framer)
        dp.HasAudio = 0;

#ifndef TURBO_PLAY_SC
    std::vector<VISTAMIXER> vistamixers;
    if (dp.HasAudio)
        EnumVistaMixers(vistamixers);
#else
    EnumVistaMixers();
#endif

    CComPtr<IMMDeviceEnumerator> deviceEnumerator = 0;
    if (dp.HasAudio)
        CoCreateInstance(__uuidof(MMDeviceEnumerator), NULL, CLSCTX_INPROC_SERVER, __uuidof(IMMDeviceEnumerator), (LPVOID*)&deviceEnumerator);

    // ---------------------- Video source
    CAPTURE cap;
    cap.ConvertHDR = dp.ConvertHDR;
    cap.Target = dp.ToSDR ? 1 : 0;
    dp.ResultHDR = false;
    int wi = 0, he = 0;
    UINT nOutput = dp.nOutput;
    RECT region = {}; // What we capture, relative to the output
    if (dp.HasVideo)
    {
        if (FAILED(cap.CreateDirect3DDevice(dp.ad)))
            return -1;

        // If we capture a window, use the monitor that shows it
        if (dp.hWnd)
        {
            int o = cap.FindOutput(MonitorFromWindow(dp.hWnd, MONITOR_DEFAULTTONEAREST));
            if (o >= 0)
                nOutput = (UINT)o;
        }
        if (!cap.Prepare(nOutput))
            return -2;
        if (dp.hWnd)
        {
            // Without the invisible borders, if DWM can tell
            RECT wr = {};
            if (FAILED(DwmGetWindowAttribute(dp.hWnd, DWMWA_EXTENDED_FRAME_BOUNDS, &wr, sizeof(wr))))
                GetWindowRect(dp.hWnd, &wr);
            OffsetRect(&wr, -cap.DesktopRect.left, -cap.DesktopRect.top);
            dp.rx = wr;
        }

        const RECT full = { 0, 0, (LONG)cap.lOutputDuplDesc.ModeDesc.Width, (LONG)cap.lOutputDuplDesc.ModeDesc.Height };
        region = full;
        if (dp.rx.right && dp.rx.bottom)
        {
            // Only what is inside the output. A window which is not visible there means full output
            RECT cl = {};
            if (IntersectRect(&cl, &dp.rx, &full))
                region = cl;
            else
                region = full;
            dp.rx = region;
        }

        // Encoders want even sizes
        if (!dp.Framer)
        {
            region.right -= (region.right - region.left) & 1;
            region.bottom -= (region.bottom - region.top) & 1;
        }
        wi = region.right - region.left;
        he = region.bottom - region.top;
        if (wi <= 0 || he <= 0)
            return -2;
    }

    // ---------------------- Audio sources
    std::vector<std::shared_ptr<AUDIOIN>> ains; // The destructor of each one stops its threads
    if (deviceEnumerator && dp.HasAudio)
    {
        const REFERENCE_TIME AudioBufferDuration = 2000000; // 200 ms, not related to fps
        for (auto& vm : vistamixers)
        {
            for (auto& xy : dp.AudioFrom)
            {
                auto& x = std::get<0>(xy);
                if (x != vm.id)
                    continue;

                std::shared_ptr<AUDIOIN> ain = std::make_shared<AUDIOIN>();
                ain->AudioDataX = std::make_shared<REBUFFER>();
                ain->id = x;
                ain->chm = std::get<1>(xy);

                deviceEnumerator->GetDevice(x.c_str(), &ain->d);
                if (!ain->d)
                    continue;

                // Format: the device's shared format in our sample rate. AUTOCONVERTPCM does the resampling
                auto& formats = vm.maps[AUDCLNT_SHAREMODE_SHARED];
                if (formats.empty())
                    continue;
                auto fo = formats.find(dp.SR);
                if (fo == formats.end())
                    fo = formats.find(48000);
                if (fo == formats.end())
                    fo = formats.find(44100);
                if (fo == formats.end())
                    fo = formats.begin();
                auto ww = fo->second;
                if (ww.Format.nChannels == 0 || (ww.Format.wBitsPerSample != 16 && ww.Format.wBitsPerSample != 32))
                    continue;
                ww.Format.nSamplesPerSec = dp.SR;
                ww.Format.nAvgBytesPerSec = dp.SR * ww.Format.nBlockAlign;
                ain->wfx = ww;

                DWORD flg = AUDCLNT_STREAMFLAGS_NOPERSIST | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
                DWORD flg1 = flg;
                if (vm.CanCapture)
                    flg1 |= AUDCLNT_STREAMFLAGS_EVENTCALLBACK;
                if (vm.CanPlay)
                    flg1 |= AUDCLNT_STREAMFLAGS_LOOPBACK;

                ain->d->Activate(__uuidof(IAudioClient), CLSCTX_ALL, NULL, (LPVOID*)&ain->ac);
                if (!ain->ac)
                    continue;
                hr = ain->ac->Initialize(AUDCLNT_SHAREMODE_SHARED, flg1, AudioBufferDuration, 0, (WAVEFORMATEX*)&ww, 0);
                if (FAILED(hr))
                    continue;
                ain->ac->GetService(__uuidof(IAudioCaptureClient), (void**)&ain->cap);
                if (!ain->cap)
                    continue;

                if (vm.CanCapture)
                {
                    ain->hEv = CreateEvent(0, 0, 0, 0);
                    hr = ain->ac->SetEventHandle(ain->hEv);
                    if (FAILED(hr))
                        continue;
                }

                if (vm.CanPlay)
                {
                    ain->d->Activate(__uuidof(IAudioClient), CLSCTX_ALL, NULL, (LPVOID*)&ain->ac2);
                    if (!ain->ac2)
                        continue;
                    hr = ain->ac2->Initialize(AUDCLNT_SHAREMODE_SHARED, flg, AudioBufferDuration, 0, (WAVEFORMATEX*)&ww, 0);
                    if (FAILED(hr))
                        continue;
                    ain->ac2->GetService(__uuidof(IAudioRenderClient), (void**)&ain->ren);
                    if (!ain->ren)
                        continue;
                    hr = ain->ac2->Start();
                    if (FAILED(hr))
                        continue;
                    ain->tSilence = std::thread(&AUDIOIN::PlaySilence, ain.get());
                }

                hr = ain->ac->Start();
                if (FAILED(hr))
                    continue;
                ain->tCapture = std::thread(&AUDIOIN::ThreadLoopCapture, ain.get());
                ains.push_back(ain);
            }
        }
    }

    if (ains.empty())
        dp.HasAudio = 0;

    // ---------------------- Sink writer
    VectorStreamX2 bs;
    bs.func = dp.Streamer;
    bs.cbx = dp.cb;
    CComPtr<IMFSinkWriter> pSinkWriter;
    DWORD OutVideoStreamIndex = 0;
    DWORD OutAudioStreamIndex = 0;
    if (dp.Framer && !dp.HasVideo)
        return -3;

    enum VIDEOMODE
    {
        VIDEO_SDR, // RGB32
        VIDEO_RGB10, // HDR10 with our Nvidia MFT
        VIDEO_P010, // HDR10 with any other HEVC encoder that supports Main10
    };
    VIDEOMODE VideoMode = VIDEO_SDR;

    auto SetHDR10 = [](IMFMediaType* mt)
        {
            mt->SetUINT32(MF_MT_VIDEO_PRIMARIES, MFVideoPrimaries_BT2020);
            mt->SetUINT32(MF_MT_TRANSFER_FUNCTION, MFVideoTransFunc_2084);
            mt->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT2020_10);
        };

    // Creates the sink writer with all its streams. Returns 0, or what DesktopCapture must return
    auto SetupWriter = [&](VIDEOMODE mode) -> int
    {
        // Only H264, HEVC and AV1. Checked before the sink writer, so no empty file is created
        const bool IsHEVC = dp.VIDEO_ENCODING_FORMAT == MFVideoFormat_HEVC || dp.VIDEO_ENCODING_FORMAT == MFVideoFormat_H265 || dp.VIDEO_ENCODING_FORMAT == MFVideoFormat_HEVC_ES;
        if (dp.HasVideo && !IsHEVC && dp.VIDEO_ENCODING_FORMAT != MFVideoFormat_H264 && dp.VIDEO_ENCODING_FORMAT != MFVideoFormat_AV1)
            return -4;

        // Forget the previous try
        pSinkWriter = 0;
        bs.d.clear();
        bs.p = 0;
        VideoMode = mode;

        CComPtr<IMFAttributes> attrs;
        MFCreateAttributes(&attrs, 0);
        if (!attrs)
            return -3;
        attrs->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, true);
        if (dp.f.empty())
        {
            if (dp.HasVideo)
                attrs->SetGUID(MF_TRANSCODE_CONTAINERTYPE, MFTranscodeContainerType_MPEG4);
            else
                attrs->SetGUID(MF_TRANSCODE_CONTAINERTYPE, MFTranscodeContainerType_MP3);
            if (dp.PrepareAttributes)
                dp.PrepareAttributes(attrs);
            hr = MFCreateSinkWriterFromURL(NULL, &bs, attrs, &pSinkWriter);
        }
        else
            hr = MFCreateSinkWriterFromURL(dp.f.c_str(), NULL, attrs, &pSinkWriter);
        if (FAILED(hr) || !pSinkWriter)
            return -3;

        // ---------------------- Video output type
        if (dp.HasVideo)
        {
            CComPtr<IMFMediaType> pMediaTypeOutVideo;
            hr = MFCreateMediaType(&pMediaTypeOutVideo);
            if (FAILED(hr)) return -4;

            pMediaTypeOutVideo->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
            pMediaTypeOutVideo->SetGUID(MF_MT_SUBTYPE, dp.VIDEO_ENCODING_FORMAT);
            pMediaTypeOutVideo->SetUINT32(MF_MT_AVG_BITRATE, dp.BR * 1000);
            MFSetAttributeSize(pMediaTypeOutVideo, MF_MT_FRAME_SIZE, wi, he);
            MFSetAttributeRatio(pMediaTypeOutVideo, MF_MT_FRAME_RATE, fps, 1);
            MFSetAttributeRatio(pMediaTypeOutVideo, MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
            pMediaTypeOutVideo->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);

            if (IsHEVC)
                pMediaTypeOutVideo->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_Normal);
            if (mode != VIDEO_SDR)
                SetHDR10(pMediaTypeOutVideo);
            if (mode == VIDEO_P010)
            {
                pMediaTypeOutVideo->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235);
                pMediaTypeOutVideo->SetUINT32(MF_MT_MPEG2_PROFILE, eAVEncH265VProfile_Main_420_10);
            }

            hr = pSinkWriter->AddStream(pMediaTypeOutVideo, &OutVideoStreamIndex);
            if (FAILED(hr)) return -5;
        }

        // ---------------------- Audio output type
        if (dp.HasAudio)
        {
            CComPtr<IMFMediaType> pMediaTypeOutAudio;
            hr = MFCreateMediaType(&pMediaTypeOutAudio);
            if (FAILED(hr)) return -6;

            hr = pMediaTypeOutAudio->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
            if (FAILED(hr)) return -7;

            // mp3
            if (dp.AUDIO_ENCODING_FORMAT == MFAudioFormat_MP3)
            {
                pMediaTypeOutAudio->SetGUID(MF_MT_SUBTYPE, dp.AUDIO_ENCODING_FORMAT);
                pMediaTypeOutAudio->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, dp.NCH);
                pMediaTypeOutAudio->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, dp.SR);
                pMediaTypeOutAudio->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, dp.ABR * 1000 / 8);
            }

            // aac, flac
            if (dp.AUDIO_ENCODING_FORMAT == MFAudioFormat_AAC || dp.AUDIO_ENCODING_FORMAT == MFAudioFormat_FLAC)
            {
                pMediaTypeOutAudio->SetGUID(MF_MT_SUBTYPE, dp.AUDIO_ENCODING_FORMAT);
                pMediaTypeOutAudio->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, dp.NCH);
                pMediaTypeOutAudio->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
                pMediaTypeOutAudio->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, dp.SR);
                pMediaTypeOutAudio->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, dp.ABR * 1000 / 8);
            }

            hr = pSinkWriter->AddStream(pMediaTypeOutAudio, &OutAudioStreamIndex);
            if (FAILED(hr)) return -8;
        }

        // ---------------------- Video input type
        if (dp.HasVideo)
        {
            CComPtr<IMFMediaType> pMediaTypeVideoIn;
            hr = MFCreateMediaType(&pMediaTypeVideoIn);
            if (FAILED(hr))
                return -9;
            pMediaTypeVideoIn->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
            MFSetAttributeSize(pMediaTypeVideoIn, MF_MT_FRAME_SIZE, wi, he);
            MFSetAttributeRatio(pMediaTypeVideoIn, MF_MT_FRAME_RATE, fps, 1);
            MFSetAttributeRatio(pMediaTypeVideoIn, MF_MT_PIXEL_ASPECT_RATIO, 1, 1);

            if (mode == VIDEO_RGB10)
            {
                // Force our Nvidia MFT encoder to load by calling first our fake guid
                pMediaTypeVideoIn->SetGUID(MF_MT_SUBTYPE, MyFakeFmt);
                hr = pSinkWriter->SetInputMediaType(OutVideoStreamIndex, pMediaTypeVideoIn, NULL);
                if (FAILED(hr)) return -10;
                pMediaTypeVideoIn->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB10); // Now put the real value
            }
            else if (mode == VIDEO_P010)
            {
                pMediaTypeVideoIn->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_P010);
                pMediaTypeVideoIn->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
                pMediaTypeVideoIn->SetUINT32(MF_MT_DEFAULT_STRIDE, wi * 2);
                pMediaTypeVideoIn->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235);
                SetHDR10(pMediaTypeVideoIn);
            }
            else
                pMediaTypeVideoIn->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
            hr = pSinkWriter->SetInputMediaType(OutVideoStreamIndex, pMediaTypeVideoIn, NULL);
            if (FAILED(hr)) return -10;

            CComPtr<ICodecAPI> ca;
            pSinkWriter->GetServiceForStream(OutVideoStreamIndex, GUID_NULL, __uuidof(ICodecAPI), (void**)&ca);
            if (ca)
            {
                auto SetCodec = [&](const GUID& g, ULONG val)
                    {
                        VARIANT v = {};
                        v.vt = VT_UI4;
                        v.ulVal = val;
                        ca->SetValue(&g, &v);
                    };
                if (dp.NumThreads)
                    SetCodec(CODECAPI_AVEncNumWorkerThreads, dp.NumThreads);
                if (dp.Qu >= 0 && dp.Qu <= 100)
                    SetCodec(CODECAPI_AVEncCommonQualityVsSpeed, dp.Qu);
                if (dp.vbrm == 1)
                    SetCodec(CODECAPI_AVEncCommonRateControlMode, eAVEncCommonRateControlMode_UnconstrainedVBR);
                if (dp.vbrm == 2)
                {
                    SetCodec(CODECAPI_AVEncCommonRateControlMode, eAVEncCommonRateControlMode_Quality);
                    SetCodec(CODECAPI_AVEncCommonQuality, dp.vbrq);
                }
                if (dp.vbrm == 3)
                    SetCodec(CODECAPI_AVEncCommonRateControlMode, eAVEncCommonRateControlMode_CBR);
            }
        }

        // ---------------------- Audio input type
        if (dp.HasAudio)
        {
            CComPtr<IMFMediaType> pMediaTypeAudioIn;
            hr = MFCreateMediaType(&pMediaTypeAudioIn);
            if (FAILED(hr)) return -11;

            pMediaTypeAudioIn->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
            pMediaTypeAudioIn->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
            pMediaTypeAudioIn->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, dp.NCH);
            pMediaTypeAudioIn->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, dp.SR);
            pMediaTypeAudioIn->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
            int BA = (int)((16 / 8) * dp.NCH);
            pMediaTypeAudioIn->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, BA);
            pMediaTypeAudioIn->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, (UINT32)(dp.SR * BA));

            hr = pSinkWriter->SetInputMediaType(OutAudioStreamIndex, pMediaTypeAudioIn, NULL);
            if (FAILED(hr)) return -12;
        }

        hr = pSinkWriter->BeginWriting();
        if (FAILED(hr)) return -13;
        return 0;
    };

    if (!dp.Framer)
    {
        int e = -10;
        if (cap.InHDR != DXGI_FORMAT_UNKNOWN)
        {
            const GUID Wanted = dp.VIDEO_ENCODING_FORMAT;
            dp.VIDEO_ENCODING_FORMAT = MFVideoFormat_HEVC;
            e = SetupWriter(VIDEO_RGB10);
            if (e)
                e = SetupWriter(VIDEO_P010);
            if (e)
            {
                // No HDR10 encoder in this computer, so SDR in the format that was asked
                dp.VIDEO_ENCODING_FORMAT = Wanted;
                cap.InHDR = DXGI_FORMAT_UNKNOWN;
            }
        }
        if (e)
            e = SetupWriter(VIDEO_SDR);
        if (e)
            return e;
    }

    // From now on the images are always like this, even if HDR is turned on or off while capturing
    const DXGI_FORMAT StartHDR = cap.InHDR;
    cap.Target = StartHDR == DXGI_FORMAT_UNKNOWN ? 1 : 2;
    dp.ResultHDR = StartHDR != DXGI_FORMAT_UNKNOWN;

    // ---------------------- Video helpers
    HRESULT hrLoop = S_OK; // Why the loop stopped
    const size_t RawFrameBytes = (size_t)wi * he * (StartHDR == DXGI_FORMAT_R16G16B16A16_FLOAT ? 8 : 4);
    bool GotImage = false; // Have we ever got a desktop image
    clk::time_point NextRetry;

    // Updates cap.buf if there is something new. Returns false if capture can't continue.
    // If the duplication is lost (UAC, lock screen, change of resolution) the last image stays and we retry.
    auto GrabFrame = [&](DWORD timeout, bool& fresh) -> bool
        {
            fresh = false;
            if (!cap.lDeskDupl)
            {
                auto now = clk::now();
                if (now < NextRetry)
                    return true;
                NextRetry = now + std::chrono::milliseconds(250);
                if (!cap.device || FAILED(cap.device->GetDeviceRemovedReason()))
                {
                    if (FAILED(cap.CreateDirect3DDevice(dp.ad)))
                        return true;
                }
                if (!cap.Prepare(nOutput))
                    return true;
            }

            DXGI_OUTDUPL_FRAME_INFO info = {};
            CComPtr<IDXGIResource> res;
            auto hrA = cap.lDeskDupl->AcquireNextFrame(timeout, &info, &res);
            if (hrA == DXGI_ERROR_WAIT_TIMEOUT)
                return true;
            if (FAILED(hrA))
            {
                cap.lDeskDupl = 0;
                return true;
            }

            // LastPresentTime 0 means that only the mouse has changed
            const bool presented = info.LastPresentTime.QuadPart != 0;
            const bool need = res && (presented || dp.Cursor || cap.buf.empty());
            bool ok = true;
            if (need)
                ok = cap.Get(res, dp.Cursor, &region);
            res = 0;
            cap.lDeskDupl->ReleaseFrame();
            if (!ok)
            {
                if (FAILED(cap.device->GetDeviceRemovedReason()))
                {
                    cap.lDeskDupl = 0;
                    return true;
                }
                hrLoop = E_FAIL;
                return false;
            }
            fresh = need;
            if (presented)
                GotImage = true;
            return true;
        };

    // What goes to the encoder or to the Framer
    std::vector<DWORD> hdrout;
    std::vector<BYTE> p010;
    const BYTE* FrameData = 0;
    size_t FrameBytes = 0;
    auto PrepareFrameData = [&]() -> HRESULT
        {
            FrameData = cap.buf.data();
            FrameBytes = cap.buf.size();
            if (StartHDR == DXGI_FORMAT_UNKNOWN || (dp.Framer && !cap.ConvertHDR))
                return S_OK;

            if (VideoMode == VIDEO_P010)
            {
                p010.resize((size_t)wi * he * 3);
                cap.color.ToP010(cap.buf.data(), wi, he, p010.data());
                FrameData = p010.data();
                FrameBytes = p010.size();
                return S_OK;
            }

            // BT.2020 PQ. The encoder can't take FP16, so ConvertHDR 0 is only for the Framer
            hdrout.resize((size_t)wi * he);
            cap.color.ToRGB10(cap.buf.data(), wi, he, hdrout.data(), cap.ConvertHDR != 1);
            FrameData = (const BYTE*)hdrout.data();
            FrameBytes = hdrout.size() * sizeof(DWORD);
            return S_OK;
        };

    // The sink writer is asynchronous, so a buffer that was given to it is never written again.
    // If the image is the same, a new sample can share the previous buffer.
    CComPtr<IMFMediaBuffer> pVideoBuffer;
    auto WriteVideo = [&](bool NewImage, LONGLONG t) -> HRESULT
        {
            HRESULT h = S_OK;
            if (NewImage || !pVideoBuffer)
            {
                pVideoBuffer = 0;
                h = MFCreateMemoryBuffer((DWORD)FrameBytes, &pVideoBuffer);
                if (FAILED(h)) return h;
                BYTE* p = 0;
                h = pVideoBuffer->Lock(&p, NULL, NULL);
                if (FAILED(h)) return h;
                memcpy(p, FrameData, FrameBytes);
                pVideoBuffer->Unlock();
                h = pVideoBuffer->SetCurrentLength((DWORD)FrameBytes);
                if (FAILED(h)) return h;
            }

            CComPtr<IMFSample> s;
            h = MFCreateSample(&s);
            if (FAILED(h)) return h;
            h = s->AddBuffer(pVideoBuffer);
            if (FAILED(h)) return h;
            h = s->SetSampleTime(t);
            if (FAILED(h)) return h;
            h = s->SetSampleDuration(FrameDuration.count());
            if (FAILED(h)) return h;
            return pSinkWriter->WriteSample(OutVideoStreamIndex, s);
        };

    // ---------------------- Audio helpers
    unsigned long long AudioFramesWritten = 0;
    std::vector<std::vector<float>> v(dp.NCH);
    std::vector<MIXBUFFER<float>> mixv(dp.NCH);

    auto DiscardAudio = [&]()
        {
            for (auto& ain : ains)
            {
                ain->Discard();
                ain->LastData = clk::now();
            }
        };

    // Writes the audio that all devices have. elapsed is the recording's time
    auto WriteAudio = [&](LONGLONG elapsed) -> HRESULT
        {
            // A device that was removed or gives nothing for 500 ms counts as silence and doesn't block the others
            auto now = clk::now();
            size_t frames = 0;
            bool live = false;
            for (auto& ain : ains)
            {
                size_t av = ain->AvFrames();
                if (av)
                    ain->LastData = now;
                else if (ain->CaptureEnded || now - ain->LastData > std::chrono::milliseconds(500))
                    continue;
                frames = live ? std::min(frames, av) : av;
                live = true;
            }
            if (!live)
            {
                unsigned long long want = (unsigned long long)elapsed * dp.SR / 10000000;
                frames = want > AudioFramesWritten ? (size_t)(want - AudioFramesWritten) : 0;
            }
            if (!frames)
                return S_OK;

            int TotalBuffers = 0;
            for (auto& ain : ains)
            {
                ain->Pop(frames);
                TotalBuffers += (int)ain->buffer.size();
            }

            for (auto& vv : v)
                vv.resize(frames);
            if (TotalBuffers == dp.NCH)
            {
                // Direct
                int ib = 0;
                for (auto& ain : ains)
                {
                    for (auto& b : ain->buffer)
                        v[ib++].swap(b);
                }
            }
            else
            {
                // Mix to all
                for (int ich = 0; ich < dp.NCH; ich++)
                {
                    mixv[ich].Set(v[ich].data());
                    mixv[ich].Reset(frames);
                    for (auto& ain : ains)
                    {
                        for (auto& b : ain->buffer)
                            mixv[ich].Put(b.data(), frames);
                    }
                    mixv[ich].Fin(frames);
                }
            }

            const DWORD bytes = (DWORD)(frames * dp.NCH * sizeof(short));
            CComPtr<IMFMediaBuffer> b;
            HRESULT h = MFCreateMemoryBuffer(bytes, &b);
            if (FAILED(h)) return h;
            BYTE* p = 0;
            h = b->Lock(&p, NULL, NULL);
            if (FAILED(h)) return h;
            short* sh = (short*)p;
            for (size_t i = 0; i < frames; i++)
            {
                for (int nch = 0; nch < dp.NCH; nch++)
                {
                    // Clamp, or else 1.0 becomes -32768
                    float V = v[nch][i] * 32768.0f;
                    *sh++ = (short)std::max(-32768.0f, std::min(32767.0f, V));
                }
            }
            b->Unlock();
            h = b->SetCurrentLength(bytes);
            if (FAILED(h)) return h;

            // Time from the total samples, so there is no rounding error that accumulates
            const LONGLONG t1 = (LONGLONG)(AudioFramesWritten * 10000000 / dp.SR);
            AudioFramesWritten += frames;
            const LONGLONG t2 = (LONGLONG)(AudioFramesWritten * 10000000 / dp.SR);

            CComPtr<IMFSample> s;
            h = MFCreateSample(&s);
            if (FAILED(h)) return h;
            h = s->AddBuffer(b);
            if (FAILED(h)) return h;
            h = s->SetSampleTime(t1);
            if (FAILED(h)) return h;
            h = s->SetSampleDuration(t2 - t1);
            if (FAILED(h)) return h;
            return pSinkWriter->WriteSample(OutAudioStreamIndex, s);
        };

    // ---------------------- Pacing
    struct TIMER
    {
        HANDLE h = 0;
        TIMER()
        {
            h = CreateWaitableTimerExW(0, 0, 0x00000002 /* CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, Windows 10 1803+ */, TIMER_ALL_ACCESS);
            if (!h)
                h = CreateWaitableTimerW(0, TRUE, 0);
        }
        ~TIMER()
        {
            if (h)
                CloseHandle(h);
        }
        void Wait(long long t)
        {
            if (t <= 0)
                return;
            LARGE_INTEGER li = {};
            li.QuadPart = -t;
            if (h && SetWaitableTimer(h, &li, 0, 0, 0, FALSE))
                WaitForSingleObject(h, INFINITE);
            else
                Sleep((DWORD)(t / 10000 + 1));
        }
    } timer;

    bool Started = false;
    bool InPause = false;
    clk::time_point StartTime;
    clk::time_point PauseTime;
    clk::duration PausedTotal = clk::duration::zero();
    clk::time_point NextTick = clk::now();

    for (;;)
    {
        // The encoder gets exactly fps. The Framer goes as fast as the desktop changes, and at least at fps
        if (!dp.Framer)
        {
            timer.Wait(std::chrono::duration_cast<hns>(NextTick - clk::now()).count());
            NextTick = std::max(NextTick + std::chrono::duration_cast<clk::duration>(FrameDuration), clk::now());
        }
        if (dp.MustEnd)
            break;

        if (dp.Pause)
        {
            if (!InPause)
            {
                InPause = true;
                PauseTime = clk::now();
            }
            DiscardAudio();
            if (dp.Framer)
                Sleep(msloop);
            continue;
        }
        if (InPause)
        {
            // The pause doesn't exist in the recording's time
            InPause = false;
            DiscardAudio();
            if (Started)
                PausedTotal += clk::now() - PauseTime;
        }

        // Get new frame
        bool NewImage = false;
        if (dp.HasVideo)
        {
            if (!Started)
            {
                // Wait for the first real image, so we don't start with garbage or black
                bool OK = true;
                auto until = clk::now() + std::chrono::seconds(1);
                while (OK && !GotImage && !dp.MustEnd && clk::now() < until)
                {
                    bool fresh = false;
                    OK = GrabFrame(100, fresh);
                    if (!cap.lDeskDupl)
                        Sleep(20);
                }
                if (!OK)
                    break;
                if (cap.buf.size() != RawFrameBytes)
                    cap.buf.assign(RawFrameBytes, 0);
                NewImage = true;
            }
            else
            {
                if (!GrabFrame(dp.Framer ? msloop : 0, NewImage))
                    break;
                if (dp.Framer && !cap.lDeskDupl)
                    Sleep(msloop);
            }
            if (NewImage)
            {
                hrLoop = PrepareFrameData();
                if (FAILED(hrLoop))
                    break;
            }
        }

        const bool FirstFrame = !Started;
        if (FirstFrame)
        {
            // Audio and video start together: whatever audio came during the initialization is thrown
            Started = true;
            DiscardAudio();
            StartTime = clk::now();
            NextTick = StartTime + std::chrono::duration_cast<clk::duration>(FrameDuration);
        }
        const LONGLONG elapsed = FirstFrame ? 0 : std::chrono::duration_cast<hns>(clk::now() - StartTime - PausedTotal).count();

        if (dp.Framer)
        {
            if (dp.Framer(cap.InHDR, wi, he, FrameData, FrameBytes, dp.cb) == S_OK)
                break;
        }
        else
        {
            if (dp.HasVideo)
            {
                hrLoop = WriteVideo(NewImage, elapsed);
                if (FAILED(hrLoop))
                    break;
            }
            if (dp.HasAudio)
            {
                hrLoop = WriteAudio(elapsed);
                if (FAILED(hrLoop))
                    break;
            }
        }

        if (dp.EndMS > 0 && (unsigned long long)(elapsed / 10000) >= dp.EndMS)
            break;
    }

    // Audio off
    for (auto& a6 : ains)
        a6->Stop();

    if (pSinkWriter)
    {
        hr = pSinkWriter->Finalize();
        if (FAILED(hr))
            return -14;
    }
    if (FAILED(hrLoop))
        return -15;
    return 0;
}
