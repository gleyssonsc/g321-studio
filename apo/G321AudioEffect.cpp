#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <audioenginebaseapo.h>
#include <objbase.h>
#include <atomic>
#include <bit>
#include <cstring>
#include <new>

#include "Equalizer.h"
#include "VoiceTransport.h"

namespace
{
constexpr GUID classId{0x2df9e5cf, 0x61b4, 0x4d00, {0xad, 0x08, 0xcf, 0x53, 0x4b, 0x07, 0x16, 0x03}};
constexpr GUID effectId{0x7cdde686, 0x00a1, 0x43d4, {0x85, 0xca, 0xd4, 0xa9, 0x73, 0x92, 0x2a, 0xf5}};
constexpr GUID processingId{0xfd7f2b29, 0x24d0, 0x4b5c, {0xb1, 0x77, 0x59, 0x2c, 0x39, 0xf9, 0xca, 0x10}};
constexpr GUID realtimeId{0x9e1d6a6d, 0xddbc, 0x4e95, {0xa4, 0xc7, 0xad, 0x64, 0xba, 0x37, 0x84, 0x6c}};
constexpr GUID configurationId{0x0e5ed805, 0xaba6, 0x49c3, {0x8f, 0x9a, 0x2b, 0x8c, 0x88, 0x9c, 0x4f, 0xa8}};
constexpr GUID systemEffectsId{0x5fa00f27, 0xadd6, 0x499a, {0x8a, 0x9d, 0x6b, 0x98, 0x52, 0x1f, 0xa7, 0x5b}};
constexpr GUID systemEffects2Id{0xbafe99d2, 0x7436, 0x44ce, {0x9e, 0x0e, 0x4d, 0x89, 0xaf, 0xbf, 0xff, 0x56}};
constexpr GUID floatFormat{3, 0, 0x10, {0x80, 0, 0, 0xaa, 0, 0x38, 0x9b, 0x71}};
constexpr wchar_t settingsKey[] = L"SOFTWARE\\G321Studio\\AudioEffect\\Settings";
constexpr APO_FLAG flags = static_cast<APO_FLAG>(APO_FLAG_DEFAULT | APO_FLAG_INPLACE);
std::atomic<ULONG> liveObjects{};

static_assert(std::atomic<std::uint64_t>::is_always_lock_free);
static_assert(sizeof(g321::Curve) == (1 + g321::frequencies.size() * 5) * sizeof(double));

using EncodedCurve = std::array<std::uint64_t, sizeof(g321::Curve) / sizeof(double)>;

class CurveMailbox
{
    std::atomic<std::uint64_t> generation{};
    std::array<std::atomic<std::uint64_t>, EncodedCurve{}.size()> values{};

public:
    void publish(const g321::Curve& curve)
    {
        const auto encoded = std::bit_cast<EncodedCurve>(curve);
        ++generation;
        for (std::size_t i = 0; i < values.size(); ++i)
            values[i].store(encoded[i]);
        ++generation;
    }

    bool read(std::uint64_t& seen, g321::Curve& curve) const
    {
        const auto previous = generation.load();
        if ((previous & 1) || previous == seen)
            return false;

        EncodedCurve encoded;
        for (std::size_t i = 0; i < values.size(); ++i)
            encoded[i] = values[i].load();
        if (generation.load() != previous)
            return false;

        curve = std::bit_cast<g321::Curve>(encoded);
        seen = previous;
        return true;
    }
};

g321::Settings readSettings()
{
    g321::Settings settings;
    DWORD size = sizeof(settings);
    const auto status = RegGetValueW(HKEY_LOCAL_MACHINE, settingsKey, L"Curve",
        RRF_RT_REG_BINARY | RRF_SUBKEY_WOW6464KEY, nullptr, &settings, &size);
    return status == ERROR_SUCCESS && size == sizeof(settings) && settings.valid() ? settings : g321::Settings{};
}

bool readFormat(IAudioMediaType* mediaType, UNCOMPRESSEDAUDIOFORMAT& format)
{
    return mediaType && SUCCEEDED(mediaType->GetUncompressedAudioFormat(&format)) &&
        format.guidFormatType == floatFormat && format.dwBytesPerSampleContainer == sizeof(float) &&
        format.dwValidBitsPerSample == 32 && format.dwSamplesPerFrame > 0 &&
        format.dwSamplesPerFrame <= g321::maxChannels &&
        format.fFramesPerSecond >= 8000 && format.fFramesPerSecond <= 384000;
}

HRESULT checkFormat(IAudioMediaType* opposite, IAudioMediaType* requested, IAudioMediaType** supported)
{
    if (!supported || !requested)
        return E_POINTER;
    *supported = nullptr;
    UNCOMPRESSEDAUDIOFORMAT format{}, other{};
    if (!readFormat(requested, format))
        return APOERR_FORMAT_NOT_SUPPORTED;
    if (opposite && (!readFormat(opposite, other) || format.dwSamplesPerFrame != other.dwSamplesPerFrame ||
        format.fFramesPerSecond != other.fFramesPerSecond || format.dwChannelMask != other.dwChannelMask))
        return APOERR_FORMAT_NOT_SUPPORTED;
    requested->AddRef();
    *supported = requested;
    return S_OK;
}

class Equalizer final : public IAudioProcessingObject, public IAudioProcessingObjectRT,
    public IAudioProcessingObjectConfiguration, public IAudioSystemEffects2
{
    class InnerUnknown final : public IUnknown
    {
        Equalizer& owner;

    public:
        explicit InnerUnknown(Equalizer& owner) : owner(owner) {}
        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** result) override
        {
            return owner.queryInner(iid, result);
        }
        ULONG STDMETHODCALLTYPE AddRef() override { return ++owner.references; }
        ULONG STDMETHODCALLTYPE Release() override
        {
            const auto remaining = --owner.references;
            if (!remaining)
                delete &owner;
            return remaining;
        }
    };

    std::atomic<ULONG> references{1};
    InnerUnknown inner{*this};
    IUnknown* const controller;
    HANDLE stopEvent = nullptr;
    HANDLE settingsThread = nullptr;
    DWORD channels = 0;
    UINT32 maxFrames = 0;
    float sampleRate = 0;
    g321::Settings initialSettings;
    CurveMailbox mailbox;
    std::uint64_t seenGeneration = 0;
    g321::FilterBank filters[2];
    unsigned activeBank = 0;
    unsigned fadeFrames = 0;
    unsigned fadeRemaining = 0;
    bool voiceEndpoint = false;
    g321::VoiceTransport voice;

public:
    explicit Equalizer(IUnknown* outer) : controller(outer ? outer : &inner) { ++liveObjects; }
    ~Equalizer() { stopReader(); --liveObjects; }

    IUnknown& innerUnknown() { return inner; }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** result) override
    {
        return controller->QueryInterface(iid, result);
    }

    ULONG STDMETHODCALLTYPE AddRef() override { return controller->AddRef(); }
    ULONG STDMETHODCALLTYPE Release() override { return controller->Release(); }

private:
    // Windows aggregates endpoint effects. Only the inner IUnknown controls this object's lifetime.
    HRESULT queryInner(REFIID iid, void** result)
    {
        if (!result)
            return E_POINTER;
        *result = nullptr;
        if (iid == IID_IUnknown)
        {
            *result = &inner;
            inner.AddRef();
            return S_OK;
        }
        if (iid == processingId)
            *result = static_cast<IAudioProcessingObject*>(this);
        else if (iid == realtimeId)
            *result = static_cast<IAudioProcessingObjectRT*>(this);
        else if (iid == configurationId)
            *result = static_cast<IAudioProcessingObjectConfiguration*>(this);
        else if (iid == systemEffectsId || iid == systemEffects2Id)
            *result = static_cast<IAudioSystemEffects2*>(this);
        else
            return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }

public:
    HRESULT STDMETHODCALLTYPE Initialize(UINT32 size, BYTE* data) override
    {
        voiceEndpoint = false;
        if (!data || size < sizeof(APOInitBaseStruct))
            return S_OK;

        // The endpoint property store is the first pointer in all three system-effect init structures.
        IPropertyStore* properties = nullptr;
        constexpr auto offset = offsetof(APOInitSystemEffects, pAPOEndpointProperties);
        APOInitBaseStruct initialization{};
        std::memcpy(&initialization, data, sizeof(initialization));
        if (initialization.cbSize != size)
            return S_OK;
        if (size >= offset + sizeof(properties))
            std::memcpy(&properties, data + offset, sizeof(properties));
        voiceEndpoint = g321::VoiceTransport::matchesEndpoint(properties);
        if (!voiceEndpoint && (size == sizeof(APOInitSystemEffects) || size == sizeof(APOInitSystemEffects2)))
        {
            IMMDeviceCollection* devices = nullptr;
            std::memcpy(&devices, data + offsetof(APOInitSystemEffects, pDeviceCollection), sizeof(devices));
            voiceEndpoint = g321::VoiceTransport::matchesEndpoint(devices);
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Reset() override
    {
        for (auto& filter : filters)
            filter.clear();
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetLatency(HNSTIME* time) override
    {
        if (!time)
            return E_POINTER;
        *time = 0;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetInputChannelCount(UINT32* count) override
    {
        if (!count)
            return E_POINTER;
        *count = channels;
        return channels ? S_OK : APOERR_NOT_INITIALIZED;
    }

    HRESULT STDMETHODCALLTYPE GetRegistrationProperties(APO_REG_PROPERTIES** result) override
    {
        if (!result)
            return E_POINTER;
        *result = static_cast<APO_REG_PROPERTIES*>(CoTaskMemAlloc(sizeof(APO_REG_PROPERTIES)));
        if (!*result)
            return E_OUTOFMEMORY;
        **result = {classId, flags, L"G321 Studio Equalizer", L"G321 Studio contributors",
            1, 0, 1, 1, 1, 1, UINT32_MAX, 1, {processingId}};
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetEffectsList(GUID** effects, UINT* count, HANDLE) override
    {
        if (!effects || !count)
            return E_POINTER;
        *count = 0;
        *effects = static_cast<GUID*>(CoTaskMemAlloc(sizeof(GUID)));
        if (!*effects)
            return E_OUTOFMEMORY;
        **effects = effectId;
        *count = 1;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE IsInputFormatSupported(IAudioMediaType* opposite, IAudioMediaType* requested,
        IAudioMediaType** supported) override { return checkFormat(opposite, requested, supported); }

    HRESULT STDMETHODCALLTYPE IsOutputFormatSupported(IAudioMediaType* opposite, IAudioMediaType* requested,
        IAudioMediaType** supported) override { return checkFormat(opposite, requested, supported); }

    HRESULT STDMETHODCALLTYPE LockForProcess(UINT32 inputCount, APO_CONNECTION_DESCRIPTOR** input,
        UINT32 outputCount, APO_CONNECTION_DESCRIPTOR** output) override
    {
        if (channels)
            return APOERR_APO_LOCKED;
        if (inputCount != 1 || outputCount != 1 || !input || !input[0] || !output || !output[0])
            return E_INVALIDARG;
        IAudioMediaType* format = nullptr;
        const auto status = checkFormat(input[0]->pFormat, output[0]->pFormat, &format);
        if (FAILED(status))
            return status;
        UNCOMPRESSEDAUDIOFORMAT details{};
        const bool valid = readFormat(format, details);
        format->Release();
        if (!valid)
            return APOERR_FORMAT_NOT_SUPPORTED;

        sampleRate = details.fFramesPerSecond;
        maxFrames = minFrames(input[0]->u32MaxFrameCount, output[0]->u32MaxFrameCount);
        initialSettings = readSettings();
        const auto curve = g321::Curve::from(initialSettings, sampleRate);
        mailbox.publish(curve);
        g321::Curve initial;
        mailbox.read(seenGeneration, initial);
        activeBank = fadeRemaining = 0;
        filters[0].reset(initial);
        fadeFrames = static_cast<unsigned>(sampleRate / 100);

        stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!stopEvent)
            return HRESULT_FROM_WIN32(GetLastError());
        settingsThread = CreateThread(nullptr, 0, &readChanges, this, 0, nullptr);
        if (!settingsThread)
        {
            const auto error = GetLastError();
            stopReader();
            return HRESULT_FROM_WIN32(error);
        }
        channels = details.dwSamplesPerFrame;
        if (voiceEndpoint && sampleRate == 48000 && channels == 2)
            voice.open();
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE UnlockForProcess() override
    {
        stopReader();
        voice.close();
        channels = 0;
        return S_OK;
    }

    UINT32 STDMETHODCALLTYPE CalcInputFrames(UINT32 frames) override { return frames; }
    UINT32 STDMETHODCALLTYPE CalcOutputFrames(UINT32 frames) override { return frames; }

    void STDMETHODCALLTYPE APOProcess(UINT32 inputCount, APO_CONNECTION_PROPERTY** input,
        UINT32 outputCount, APO_CONNECTION_PROPERTY** output) override
    {
        if (inputCount != 1 || outputCount != 1 || !input || !input[0] || !output || !output[0])
            return;
        const auto& source = *input[0];
        auto& target = *output[0];
        const auto frames = minFrames(source.u32ValidFrameCount, maxFrames);
        const bool silent = source.u32BufferFlags == BUFFER_SILENT;
        if (!channels || !target.pBuffer || (!silent && (!source.pBuffer || source.u32BufferFlags != BUFFER_VALID)))
        {
            target.u32ValidFrameCount = 0;
            target.u32BufferFlags = BUFFER_INVALID;
            return;
        }

        g321::Curve latest;
        if (!fadeRemaining && mailbox.read(seenGeneration, latest))
        {
            filters[1 - activeBank].reset(latest);
            fadeRemaining = fadeFrames;
        }

        const auto voiceFrames = voice.read(frames);
        bool outputSilent = silent;
        auto* to = reinterpret_cast<float*>(target.pBuffer);
        const auto* from = reinterpret_cast<const float*>(source.pBuffer);
        for (UINT32 frame = 0; frame < frames; ++frame)
        {
            const double mix = fadeRemaining ? 1. - static_cast<double>(fadeRemaining) / fadeFrames : 0.;
            const float monitor = frame < voiceFrames ? voice[frame] : 0.f;
            for (DWORD channel = 0; channel < channels; ++channel)
            {
                const auto i = static_cast<std::size_t>(frame) * channels + channel;
                const float sample = (silent || !std::isfinite(from[i]) ? 0.f : from[i]) + monitor;
                double value = filters[activeBank].process(sample, channel);
                if (fadeRemaining)
                    value += (filters[1 - activeBank].process(sample, channel) - value) * mix;
                to[i] = static_cast<float>(value);
                outputSilent = outputSilent && to[i] == 0.f;
            }
            if (fadeRemaining && --fadeRemaining == 0)
                activeBank = 1 - activeBank;
        }
        target.u32ValidFrameCount = frames;
        target.u32BufferFlags = outputSilent ? BUFFER_SILENT : BUFFER_VALID;
    }

private:
    static UINT32 minFrames(UINT32 a, UINT32 b) { return a < b ? a : b; }

    static DWORD WINAPI readChanges(void* opaque)
    {
        auto& self = *static_cast<Equalizer*>(opaque);
        auto current = self.initialSettings;
        while (WaitForSingleObject(self.stopEvent, 80) == WAIT_TIMEOUT)
        {
            const auto updated = readSettings();
            if (updated != current)
            {
                self.mailbox.publish(g321::Curve::from(updated, self.sampleRate));
                current = updated;
            }
        }
        return 0;
    }

    void stopReader()
    {
        if (settingsThread)
        {
            SetEvent(stopEvent);
            WaitForSingleObject(settingsThread, INFINITE);
            CloseHandle(settingsThread);
            settingsThread = nullptr;
        }
        if (stopEvent)
        {
            CloseHandle(stopEvent);
            stopEvent = nullptr;
        }
    }
};

class Factory final : public IClassFactory
{
    std::atomic<ULONG> references{1};

public:
    Factory() { ++liveObjects; }
    ~Factory() { --liveObjects; }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** result) override
    {
        if (!result)
            return E_POINTER;
        *result = nullptr;
        if (iid != IID_IUnknown && iid != IID_IClassFactory)
            return E_NOINTERFACE;
        *result = this;
        AddRef();
        return S_OK;
    }

    ULONG STDMETHODCALLTYPE AddRef() override { return ++references; }
    ULONG STDMETHODCALLTYPE Release() override
    {
        const auto remaining = --references;
        if (!remaining)
            delete this;
        return remaining;
    }

    HRESULT STDMETHODCALLTYPE CreateInstance(IUnknown* outer, REFIID iid, void** result) override
    {
        if (!result)
            return E_POINTER;
        *result = nullptr;
        if (outer && iid != IID_IUnknown)
            return CLASS_E_NOAGGREGATION;
        auto* effect = new (std::nothrow) Equalizer(outer);
        if (!effect)
            return E_OUTOFMEMORY;
        auto& unknown = effect->innerUnknown();
        const auto status = unknown.QueryInterface(iid, result);
        unknown.Release();
        return status;
    }

    HRESULT STDMETHODCALLTYPE LockServer(BOOL lock) override
    {
        if (lock)
            ++liveObjects;
        else
            --liveObjects;
        return S_OK;
    }
};
}

extern "C" HRESULT WINAPI DllGetClassObject(REFCLSID clsid, REFIID iid, void** result)
{
    if (!result)
        return E_POINTER;
    *result = nullptr;
    if (clsid != classId)
        return CLASS_E_CLASSNOTAVAILABLE;
    auto* factory = new (std::nothrow) Factory;
    if (!factory)
        return E_OUTOFMEMORY;
    const auto status = factory->QueryInterface(iid, result);
    factory->Release();
    return status;
}

extern "C" HRESULT WINAPI DllCanUnloadNow()
{
    return liveObjects.load() ? S_FALSE : S_OK;
}
