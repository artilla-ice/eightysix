#include <Audio/WasapiCapture.hpp>

#ifdef _WIN32

#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <functiondiscoverykeys_devpkey.h>
#include <cmath>
#include <algorithm>
#include <spdlog/spdlog.h>

// {BCDE0395-E52F-467C-8E3D-C4579291692E}
static const CLSID CLSID_MMDeviceEnumerator_  = __uuidof(MMDeviceEnumerator);
static const IID   IID_IMMDeviceEnumerator_    = __uuidof(IMMDeviceEnumerator);
static const IID   IID_IAudioClient_           = __uuidof(IAudioClient);
static const IID   IID_IAudioCaptureClient_    = __uuidof(IAudioCaptureClient);

namespace eighty
{

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

static std::string WideToUtf8(const wchar_t* wide)
{
    if (!wide || !wide[0])
        return {};
    int len = WideCharToMultiByte(CP_UTF8, 0, wide, -1, nullptr, 0, nullptr, nullptr);
    if (len <= 0)
        return {};
    std::string out(static_cast<size_t>(len - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide, -1, out.data(), len, nullptr, nullptr);
    return out;
}

template <class T>
static void SafeRelease(T*& ptr)
{
    if (ptr)
    {
        ptr->Release();
        ptr = nullptr;
    }
}

// ---------------------------------------------------------------------------
// Constructor / Destructor
// ---------------------------------------------------------------------------

WasapiCapture::WasapiCapture()
{
    ringBuffer_.resize(kRingSize, 0);

    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(hr) && hr != RPC_E_CHANGED_MODE)
    {
        spdlog::error("WasapiCapture: CoInitializeEx failed: 0x{:08X}", static_cast<unsigned>(hr));
        error_ = "COM initialization failed";
        return;
    }

    hr = CoCreateInstance(
        CLSID_MMDeviceEnumerator_, nullptr, CLSCTX_ALL,
        IID_IMMDeviceEnumerator_, reinterpret_cast<void**>(&enumerator_));

    if (FAILED(hr) || !enumerator_)
    {
        spdlog::error("WasapiCapture: Failed to create device enumerator: 0x{:08X}", static_cast<unsigned>(hr));
        error_ = "Failed to create device enumerator";
    }
}

WasapiCapture::~WasapiCapture()
{
    Stop();
    SafeRelease(enumerator_);
    CoUninitialize();
}

// ---------------------------------------------------------------------------
// IsAvailable
// ---------------------------------------------------------------------------

bool WasapiCapture::IsAvailable() const
{
    return enumerator_ != nullptr;
}

// ---------------------------------------------------------------------------
// EnumerateDevices
// ---------------------------------------------------------------------------

std::vector<AudioDevice> WasapiCapture::EnumerateDevices() const
{
    std::vector<AudioDevice> devices;

    if (!enumerator_)
        return devices;

    IMMDeviceCollection* collection = nullptr;
    HRESULT hr = enumerator_->EnumAudioEndpoints(eCapture, DEVICE_STATE_ACTIVE, &collection);
    if (FAILED(hr) || !collection)
        return devices;

    UINT count = 0;
    collection->GetCount(&count);

    // Find default capture device ID for marking
    IMMDevice* defaultDev = nullptr;
    std::wstring defaultId;
    hr = enumerator_->GetDefaultAudioEndpoint(eCapture, eConsole, &defaultDev);
    if (SUCCEEDED(hr) && defaultDev)
    {
        LPWSTR id = nullptr;
        defaultDev->GetId(&id);
        if (id)
        {
            defaultId = id;
            CoTaskMemFree(id);
        }
        defaultDev->Release();
    }

    for (UINT i = 0; i < count; ++i)
    {
        IMMDevice* device = nullptr;
        hr = collection->Item(i, &device);
        if (FAILED(hr) || !device)
            continue;

        AudioDevice ad;
        ad.index = static_cast<int>(i);

        // Check if this is the default device
        LPWSTR devId = nullptr;
        device->GetId(&devId);
        if (devId)
        {
            if (defaultId == devId)
                ad.isDefault = true;
            CoTaskMemFree(devId);
        }

        // Get friendly name
        IPropertyStore* props = nullptr;
        hr = device->OpenPropertyStore(STGM_READ, &props);
        if (SUCCEEDED(hr) && props)
        {
            PROPVARIANT varName;
            PropVariantInit(&varName);
            hr = props->GetValue(PKEY_Device_FriendlyName, &varName);
            if (SUCCEEDED(hr) && varName.vt == VT_LPWSTR && varName.pwszVal)
            {
                ad.name = WideToUtf8(varName.pwszVal);
            }
            PropVariantClear(&varName);
            props->Release();
        }

        // Try to get format info from the device
        IAudioClient* tempClient = nullptr;
        hr = device->Activate(IID_IAudioClient_, CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&tempClient));
        if (SUCCEEDED(hr) && tempClient)
        {
            WAVEFORMATEX* mixFmt = nullptr;
            hr = tempClient->GetMixFormat(&mixFmt);
            if (SUCCEEDED(hr) && mixFmt)
            {
                ad.sampleRate = static_cast<int>(mixFmt->nSamplesPerSec);
                ad.channels   = static_cast<int>(mixFmt->nChannels);
                CoTaskMemFree(mixFmt);
            }
            tempClient->Release();
        }

        device->Release();
        devices.push_back(std::move(ad));
    }

    collection->Release();

    // Enumerate render (output) devices as loopback capture sources
    // Indices continue after capture devices: count..count+renderCount-1
    {
        IMMDeviceCollection* renderCollection = nullptr;
        hr = enumerator_->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &renderCollection);
        if (SUCCEEDED(hr) && renderCollection)
        {
            UINT renderCount = 0;
            renderCollection->GetCount(&renderCount);

            // Find default render device ID
            IMMDevice* defaultRender = nullptr;
            std::wstring defaultRenderId;
            hr = enumerator_->GetDefaultAudioEndpoint(eRender, eConsole, &defaultRender);
            if (SUCCEEDED(hr) && defaultRender)
            {
                LPWSTR rid = nullptr;
                defaultRender->GetId(&rid);
                if (rid) { defaultRenderId = rid; CoTaskMemFree(rid); }
                defaultRender->Release();
            }

            for (UINT r = 0; r < renderCount; ++r)
            {
                IMMDevice* rDevice = nullptr;
                hr = renderCollection->Item(r, &rDevice);
                if (FAILED(hr) || !rDevice) continue;

                AudioDevice ad;
                ad.index      = static_cast<int>(count + r);
                ad.isLoopback = true;

                LPWSTR rDevId = nullptr;
                rDevice->GetId(&rDevId);
                if (rDevId)
                {
                    if (defaultRenderId == rDevId)
                        ad.isDefault = true;
                    CoTaskMemFree(rDevId);
                }

                IPropertyStore* rProps = nullptr;
                hr = rDevice->OpenPropertyStore(STGM_READ, &rProps);
                if (SUCCEEDED(hr) && rProps)
                {
                    PROPVARIANT varName;
                    PropVariantInit(&varName);
                    hr = rProps->GetValue(PKEY_Device_FriendlyName, &varName);
                    if (SUCCEEDED(hr) && varName.vt == VT_LPWSTR && varName.pwszVal)
                        ad.name = WideToUtf8(varName.pwszVal);
                    PropVariantClear(&varName);
                    rProps->Release();
                }

                IAudioClient* tempClient = nullptr;
                hr = rDevice->Activate(IID_IAudioClient_, CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&tempClient));
                if (SUCCEEDED(hr) && tempClient)
                {
                    WAVEFORMATEX* mixFmt = nullptr;
                    hr = tempClient->GetMixFormat(&mixFmt);
                    if (SUCCEEDED(hr) && mixFmt)
                    {
                        ad.sampleRate = static_cast<int>(mixFmt->nSamplesPerSec);
                        ad.channels   = static_cast<int>(mixFmt->nChannels);
                        CoTaskMemFree(mixFmt);
                    }
                    tempClient->Release();
                }

                rDevice->Release();
                devices.push_back(std::move(ad));
            }

            renderCollection->Release();
        }
    }

    return devices;
}

// ---------------------------------------------------------------------------
// Start
// ---------------------------------------------------------------------------

bool WasapiCapture::Start(int deviceIndex, int sampleRate)
{
    if (!streams_.empty())
    {
        spdlog::warn("WasapiCapture::Start called while already capturing");
        return true;
    }

    if (!enumerator_)
    {
        error_ = "Device enumerator not available";
        return false;
    }

    sampleRate_ = sampleRate;
    error_.clear();

    // Reset ring buffer state
    {
        std::lock_guard<std::mutex> lock(bufferMutex_);
        writePos_     = 0;
        readPos_      = 0;
        available_    = 0;
        totalSamples_ = 0;
        std::fill(ringBuffer_.begin(), ringBuffer_.end(), int16_t{0});
    }

    if (deviceIndex == kCaptureAllDevices)
        return StartAllDevices();
    else
        return StartSingleDevice(deviceIndex);
}

// ---------------------------------------------------------------------------
// StartSingleDevice (opens one capture endpoint)
// ---------------------------------------------------------------------------

bool WasapiCapture::StartSingleDevice(int deviceIndex)
{
    auto allDevices  = EnumerateDevices();
    bool isLoopback  = false;
    std::string devName;

    if (deviceIndex >= 0 && deviceIndex < static_cast<int>(allDevices.size()))
    {
        isLoopback = allDevices[deviceIndex].isLoopback;
        devName = allDevices[deviceIndex].name;
    }

    // Count capture devices to compute render index offset
    int captureCount = 0;
    for (auto& d : allDevices)
        if (!d.isLoopback) captureCount++;

    // Acquire the IMMDevice
    IMMDevice* device = nullptr;
    HRESULT hr = S_OK;

    if (outputOnly_ && !isLoopback)
    {
        error_ = "Auto-send requires an output device";
        return false;
    }
    if (isLoopback)
    {
        // Render device index = deviceIndex - captureCount
        int renderIdx = deviceIndex - captureCount;
        IMMDeviceCollection* renderCollection = nullptr;
        hr = enumerator_->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &renderCollection);
        if (FAILED(hr) || !renderCollection)
        {
            error_ = "Failed to enumerate render devices";
            spdlog::error("WasapiCapture: {}", error_);
            return false;
        }
        hr = renderCollection->Item(static_cast<UINT>(renderIdx), &device);
        renderCollection->Release();

        if (FAILED(hr) || !device)
        {
            error_ = "Failed to get render device at index " + std::to_string(renderIdx);
            spdlog::error("WasapiCapture: {}", error_);
            return false;
        }
        deviceName_ = devName.empty() ? "Loopback Device" : devName;
    }
    else if (deviceIndex == -1)
    {
        hr = enumerator_->GetDefaultAudioEndpoint(eCapture, eConsole, &device);
        if (FAILED(hr) || !device)
        {
            error_ = "Failed to get default capture device";
            spdlog::error("WasapiCapture: {}", error_);
            return false;
        }
        deviceName_ = "Default Capture Device";
        IPropertyStore* props = nullptr;
        hr = device->OpenPropertyStore(STGM_READ, &props);
        if (SUCCEEDED(hr) && props)
        {
            PROPVARIANT varName;
            PropVariantInit(&varName);
            hr = props->GetValue(PKEY_Device_FriendlyName, &varName);
            if (SUCCEEDED(hr) && varName.vt == VT_LPWSTR && varName.pwszVal)
                deviceName_ = WideToUtf8(varName.pwszVal);
            PropVariantClear(&varName);
            props->Release();
        }
    }
    else
    {
        IMMDeviceCollection* collection = nullptr;
        hr = enumerator_->EnumAudioEndpoints(eCapture, DEVICE_STATE_ACTIVE, &collection);
        if (FAILED(hr) || !collection)
        {
            error_ = "Failed to enumerate capture devices";
            spdlog::error("WasapiCapture: {}", error_);
            return false;
        }

        hr = collection->Item(static_cast<UINT>(deviceIndex), &device);
        collection->Release();

        if (FAILED(hr) || !device)
        {
            error_ = "Failed to get capture device at index " + std::to_string(deviceIndex);
            spdlog::error("WasapiCapture: {}", error_);
            return false;
        }

        deviceName_ = "Capture Device " + std::to_string(deviceIndex);
        IPropertyStore* props = nullptr;
        hr = device->OpenPropertyStore(STGM_READ, &props);
        if (SUCCEEDED(hr) && props)
        {
            PROPVARIANT varName;
            PropVariantInit(&varName);
            hr = props->GetValue(PKEY_Device_FriendlyName, &varName);
            if (SUCCEEDED(hr) && varName.vt == VT_LPWSTR && varName.pwszVal)
                deviceName_ = WideToUtf8(varName.pwszVal);
            PropVariantClear(&varName);
            props->Release();
        }
    }

    // Build a CaptureStream for this device
    auto stream = std::make_unique<CaptureStream>();
    stream->isLoopback = isLoopback;
    stream->deviceName = deviceName_;

    hr = device->Activate(IID_IAudioClient_, CLSCTX_ALL, nullptr,
                          reinterpret_cast<void**>(&stream->audioClient));
    device->Release();

    if (FAILED(hr) || !stream->audioClient)
    {
        error_ = "Failed to activate IAudioClient";
        spdlog::error("WasapiCapture: {} (0x{:08X})", error_, static_cast<unsigned>(hr));
        return false;
    }

    WAVEFORMATEX* mixFormat = nullptr;
    hr = stream->audioClient->GetMixFormat(&mixFormat);
    if (FAILED(hr) || !mixFormat)
    {
        error_ = "Failed to get mix format";
        spdlog::error("WasapiCapture: {}", error_);
        SafeRelease(stream->audioClient);
        return false;
    }

    stream->nativeSampleRate = static_cast<int>(mixFormat->nSamplesPerSec);
    stream->nativeChannels   = static_cast<int>(mixFormat->nChannels);

    spdlog::info("WasapiCapture: Native format: {}Hz, {} channels",
                 stream->nativeSampleRate, stream->nativeChannels);

    DWORD streamFlags = 0;
    if (isLoopback)
        streamFlags |= AUDCLNT_STREAMFLAGS_LOOPBACK;

    REFERENCE_TIME bufferDuration = 500000; // 50ms
    hr = stream->audioClient->Initialize(
        AUDCLNT_SHAREMODE_SHARED, streamFlags, bufferDuration, 0, mixFormat, nullptr);
    CoTaskMemFree(mixFormat);

    if (FAILED(hr))
    {
        error_ = "Failed to initialize audio client";
        spdlog::error("WasapiCapture: {} (0x{:08X})", error_, static_cast<unsigned>(hr));
        SafeRelease(stream->audioClient);
        return false;
    }

    hr = stream->audioClient->GetService(IID_IAudioCaptureClient_,
                                        reinterpret_cast<void**>(&stream->captureClient));
    if (FAILED(hr) || !stream->captureClient)
    {
        error_ = "Failed to get IAudioCaptureClient";
        spdlog::error("WasapiCapture: {} (0x{:08X})", error_, static_cast<unsigned>(hr));
        SafeRelease(stream->audioClient);
        return false;
    }

    hr = stream->audioClient->Start();
    if (FAILED(hr))
    {
        error_ = "Failed to start audio stream";
        spdlog::error("WasapiCapture: {} (0x{:08X})", error_, static_cast<unsigned>(hr));
        SafeRelease(stream->captureClient);
        SafeRelease(stream->audioClient);
        return false;
    }

    stream->running = true;
    streams_.push_back(std::move(stream));
    auto& s = *streams_.back();
    s.thread = std::thread(&WasapiCapture::CaptureThreadFunc, this, std::ref(s));

    spdlog::info("WasapiCapture: Started capturing from '{}' (native {}Hz/{}ch, output {}Hz/mono{})",
                 deviceName_, s.nativeSampleRate, s.nativeChannels, sampleRate_,
                 isLoopback ? ", loopback" : "");

    return true;
}

// ---------------------------------------------------------------------------
// StartAllDevices (opens ALL capture endpoints + loopback simultaneously)
// ---------------------------------------------------------------------------

bool WasapiCapture::StartAllDevices()
{
    auto allDevices = EnumerateDevices();
    if (allDevices.empty())
    {
        error_ = "No devices found";
        return false;
    }

    // Count capture devices to compute render index offset
    int captureCount = 0;
    for (auto& d : allDevices)
        if (!d.isLoopback) captureCount++;

    int opened = 0;
    std::string failedDevices;

    for (auto& dev : allDevices)
    {
        if (outputOnly_ && !dev.isLoopback) continue;
        IMMDevice* device = nullptr;
        HRESULT hr = S_OK;

        if (dev.isLoopback)
        {
            int renderIdx = dev.index - captureCount;
            IMMDeviceCollection* renderCollection = nullptr;
            hr = enumerator_->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &renderCollection);
            if (SUCCEEDED(hr) && renderCollection)
            {
                hr = renderCollection->Item(static_cast<UINT>(renderIdx), &device);
                renderCollection->Release();
            }
        }
        else
        {
            IMMDeviceCollection* collection = nullptr;
            hr = enumerator_->EnumAudioEndpoints(eCapture, DEVICE_STATE_ACTIVE, &collection);
            if (SUCCEEDED(hr) && collection)
            {
                hr = collection->Item(static_cast<UINT>(dev.index), &device);
                collection->Release();
            }
        }

        if (FAILED(hr) || !device)
        {
            spdlog::warn("WasapiCapture: Failed to open '{}', skipping", dev.name);
            if (!failedDevices.empty()) failedDevices += ", ";
            failedDevices += dev.name;
            continue;
        }

        auto stream = std::make_unique<CaptureStream>();
        stream->isLoopback = dev.isLoopback;
        stream->deviceName = dev.name;

        hr = device->Activate(IID_IAudioClient_, CLSCTX_ALL, nullptr,
                              reinterpret_cast<void**>(&stream->audioClient));
        device->Release();

        if (FAILED(hr) || !stream->audioClient)
        {
            spdlog::warn("WasapiCapture: Failed to activate IAudioClient for '{}', skipping", dev.name);
            if (!failedDevices.empty()) failedDevices += ", ";
            failedDevices += dev.name;
            continue;
        }

        WAVEFORMATEX* mixFormat = nullptr;
        hr = stream->audioClient->GetMixFormat(&mixFormat);
        if (FAILED(hr) || !mixFormat)
        {
            spdlog::warn("WasapiCapture: Failed to get mix format for '{}', skipping", dev.name);
            SafeRelease(stream->audioClient);
            if (!failedDevices.empty()) failedDevices += ", ";
            failedDevices += dev.name;
            continue;
        }

        stream->nativeSampleRate = static_cast<int>(mixFormat->nSamplesPerSec);
        stream->nativeChannels   = static_cast<int>(mixFormat->nChannels);

        DWORD streamFlags = 0;
        if (dev.isLoopback)
            streamFlags |= AUDCLNT_STREAMFLAGS_LOOPBACK;

        REFERENCE_TIME bufferDuration = 500000; // 50ms
        hr = stream->audioClient->Initialize(
            AUDCLNT_SHAREMODE_SHARED, streamFlags, bufferDuration, 0, mixFormat, nullptr);
        CoTaskMemFree(mixFormat);

        if (FAILED(hr))
        {
            spdlog::warn("WasapiCapture: Failed to init audio client for '{}' (0x{:08X}), skipping",
                         dev.name, static_cast<unsigned>(hr));
            SafeRelease(stream->audioClient);
            if (!failedDevices.empty()) failedDevices += ", ";
            failedDevices += dev.name;
            continue;
        }

        hr = stream->audioClient->GetService(IID_IAudioCaptureClient_,
                                            reinterpret_cast<void**>(&stream->captureClient));
        if (FAILED(hr) || !stream->captureClient)
        {
            spdlog::warn("WasapiCapture: Failed to get capture client for '{}', skipping", dev.name);
            SafeRelease(stream->audioClient);
            if (!failedDevices.empty()) failedDevices += ", ";
            failedDevices += dev.name;
            continue;
        }

        hr = stream->audioClient->Start();
        if (FAILED(hr))
        {
            spdlog::warn("WasapiCapture: Failed to start stream for '{}' (0x{:08X}), skipping",
                         dev.name, static_cast<unsigned>(hr));
            SafeRelease(stream->captureClient);
            SafeRelease(stream->audioClient);
            if (!failedDevices.empty()) failedDevices += ", ";
            failedDevices += dev.name;
            continue;
        }

        stream->running = true;
        streams_.push_back(std::move(stream));
        opened++;

        spdlog::info("WasapiCapture: Opened '{}' ({}Hz/{}ch{})",
                     dev.name, streams_.back()->nativeSampleRate, streams_.back()->nativeChannels,
                     dev.isLoopback ? ", loopback" : "");
    }

    if (opened == 0)
    {
        error_ = "Failed to open any capture device";
        return false;
    }

    // Launch capture threads for all streams
    for (auto& s : streams_)
        s->thread = std::thread(&WasapiCapture::CaptureThreadFunc, this, std::ref(*s));

    deviceName_ = "All Inputs (" + std::to_string(opened) + " devices)";
    spdlog::info("WasapiCapture: Started capturing from {} devices", opened);

    if (!failedDevices.empty())
        spdlog::warn("WasapiCapture: Failed to open: {}", failedDevices);

    return true;
}

// ---------------------------------------------------------------------------
// CaptureThreadFunc
// ---------------------------------------------------------------------------

void WasapiCapture::CaptureThreadFunc(CaptureStream& stream)
{
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    double resamplePos = 0.0;
    uint64_t cursor = 0;
    const double resampleRatio = (stream.nativeSampleRate > 0 && sampleRate_ > 0)
        ? static_cast<double>(stream.nativeSampleRate) / static_cast<double>(sampleRate_)
        : 1.0;

    while (stream.running)
    {
        UINT32 packetLength = 0;
        HRESULT hr = stream.captureClient->GetNextPacketSize(&packetLength);
        if (FAILED(hr))
        {
            spdlog::error("WasapiCapture [{}]: GetNextPacketSize failed: 0x{:08X}",
                          stream.deviceName, static_cast<unsigned>(hr));
            break;
        }

        while (packetLength > 0 && stream.running)
        {
            BYTE*  data   = nullptr;
            UINT32 frames = 0;
            DWORD  flags  = 0;

            hr = stream.captureClient->GetBuffer(&data, &frames, &flags, nullptr, nullptr);
            if (FAILED(hr))
            {
                spdlog::error("WasapiCapture [{}]: GetBuffer failed: 0x{:08X}",
                              stream.deviceName, static_cast<unsigned>(hr));
                break;
            }

            if (frames > 0)
            {
                bool isSilent = (flags & AUDCLNT_BUFFERFLAGS_SILENT) != 0;

                // Convert native format to mono int16 samples
                std::vector<int16_t> monoSamples;
                monoSamples.reserve(frames);

                for (UINT32 f = 0; f < frames; ++f)
                {
                    int32_t monoAccum = 0;

                    if (isSilent)
                    {
                        monoAccum = 0;
                    }
                    else
                    {
                        const float* floatData = reinterpret_cast<const float*>(data);
                        float sum = 0.0f;
                        for (int ch = 0; ch < stream.nativeChannels; ++ch)
                            sum += floatData[f * stream.nativeChannels + ch];
                        float monoFloat = sum / static_cast<float>(stream.nativeChannels);
                        monoFloat = std::clamp(monoFloat, -1.0f, 1.0f);
                        monoAccum = static_cast<int32_t>(monoFloat * 32767.0f);
                    }

                    monoSamples.push_back(static_cast<int16_t>(std::clamp(monoAccum, -32768, 32767)));
                }

                // Resample from nativeSampleRate to sampleRate_ if they differ
                std::vector<int16_t> outputSamples;
                if (stream.nativeSampleRate != sampleRate_ && stream.nativeSampleRate > 0 && sampleRate_ > 0)
                {
                    size_t inputLen = monoSamples.size();
                    outputSamples.reserve(static_cast<size_t>(
                        static_cast<double>(inputLen) / resampleRatio) + 2);

                    while (resamplePos < static_cast<double>(inputLen))
                    {
                        size_t idx = static_cast<size_t>(resamplePos);
                        double frac = resamplePos - static_cast<double>(idx);

                        int16_t s0 = monoSamples[idx];
                        int16_t s1 = (idx + 1 < inputLen) ? monoSamples[idx + 1] : s0;
                        double interp = static_cast<double>(s0) * (1.0 - frac) + static_cast<double>(s1) * frac;
                        outputSamples.push_back(static_cast<int16_t>(
                            std::clamp(static_cast<int>(std::round(interp)), -32768, 32767)));

                        resamplePos += resampleRatio;
                    }

                    resamplePos -= static_cast<double>(inputLen);
                }
                else
                {
                    outputSamples = std::move(monoSamples);
                }

                // Mix simultaneous sources on one timeline. Resume near the
                // newest packet when a loopback endpoint wakes after silence.
                if (!outputSamples.empty())
                {
                    std::lock_guard<std::mutex> lock(bufferMutex_);
                    const uint64_t oldest = totalSamples_ - available_;
                    if (cursor < oldest || totalSamples_ - cursor > static_cast<uint64_t>(sampleRate_ / 10))
                        cursor = totalSamples_ - std::min(available_, outputSamples.size());
                    for (int16_t sample : outputSamples)
                    {
                        if (cursor++ < totalSamples_)
                        {
                            auto& dst = ringBuffer_[(cursor - 1) % kRingSize];
                            dst = static_cast<int16_t>(std::clamp(int(dst) + sample, -32768, 32767));
                            continue;
                        }
                        ++totalSamples_;
                        ringBuffer_[writePos_] = sample;
                        writePos_ = (writePos_ + 1) % kRingSize;
                        if (available_ < kRingSize)
                        {
                            ++available_;
                        }
                        else
                        {
                            readPos_ = (readPos_ + 1) % kRingSize;
                        }
                    }
                }
            }

            stream.captureClient->ReleaseBuffer(frames);

            hr = stream.captureClient->GetNextPacketSize(&packetLength);
            if (FAILED(hr))
            {
                spdlog::error("WasapiCapture [{}]: GetNextPacketSize failed in loop: 0x{:08X}",
                              stream.deviceName, static_cast<unsigned>(hr));
                packetLength = 0;
            }
        }

        Sleep(10);
    }

    CoUninitialize();
}

// ---------------------------------------------------------------------------
// Stop
// ---------------------------------------------------------------------------

void WasapiCapture::Stop()
{
    if (streams_.empty())
        return;

    // Signal all threads to stop first
    for (auto& s : streams_)
        s->running = false;

    // Then join and cleanup
    for (auto& s : streams_)
    {
        if (s->thread.joinable())
            s->thread.join();

        if (s->audioClient)
            s->audioClient->Stop();

        SafeRelease(s->captureClient);
        SafeRelease(s->audioClient);
    }

    streams_.clear();
    spdlog::info("WasapiCapture: Stopped capturing");
}

// ---------------------------------------------------------------------------
// IsCapturing
// ---------------------------------------------------------------------------

bool WasapiCapture::IsCapturing() const
{
    for (auto& s : streams_)
        if (s->running)
            return true;
    return false;
}

// ---------------------------------------------------------------------------
// ReadSamples
// ---------------------------------------------------------------------------

size_t WasapiCapture::ReadSamples(std::vector<int16_t>& out, size_t maxSamples)
{
    std::lock_guard<std::mutex> lock(bufferMutex_);

    // Allow slower endpoints 60 ms to contribute before consuming the mix.
    const size_t hold = !outputOnly_ && streams_.size() > 1 ? sampleRate_ * 60 / 1000 : 0;
    size_t toRead = std::min(available_ - std::min(available_, hold), maxSamples);
    out.resize(toRead);

    for (size_t i = 0; i < toRead; ++i)
    {
        out[i] = ringBuffer_[readPos_];
        readPos_ = (readPos_ + 1) % kRingSize;
    }

    available_ -= toRead;
    return toRead;
}

// ---------------------------------------------------------------------------
// GetInfo
// ---------------------------------------------------------------------------

AudioCaptureInfo WasapiCapture::GetInfo() const
{
    AudioCaptureInfo info;
    info.backendName = "WASAPI";
    info.deviceName  = deviceName_;
    info.sampleRate  = sampleRate_;
    info.channels    = 1; // always mono output
    info.error       = error_;

    bool anyRunning = IsCapturing();

    if (!error_.empty() && !anyRunning)
    {
        info.state = AudioBackendState::Error;
    }
    else if (anyRunning)
    {
        info.state = AudioBackendState::Capturing;
    }
    else
    {
        info.state = AudioBackendState::Idle;
    }

    // Compute approximate level in dB from recent ring buffer content
    {
        std::lock_guard<std::mutex> lock(bufferMutex_);
        info.samplesRead = totalSamples_;

        if (available_ > 0)
        {
            size_t peekCount = std::min(available_, size_t{1600}); // ~100ms at 16kHz
            double sumSq = 0.0;
            size_t pos = (writePos_ + kRingSize - peekCount) % kRingSize;
            for (size_t i = 0; i < peekCount; ++i)
            {
                double s = static_cast<double>(ringBuffer_[pos]) / 32768.0;
                sumSq += s * s;
                pos = (pos + 1) % kRingSize;
            }
            double rms = std::sqrt(sumSq / static_cast<double>(peekCount));
            info.levelDb = (rms > 1e-10)
                ? static_cast<float>(20.0 * std::log10(rms))
                : -60.0f;
        }
        else
        {
            info.levelDb = -60.0f;
        }
    }

    return info;
}

// ---------------------------------------------------------------------------
// GetError
// ---------------------------------------------------------------------------

std::string WasapiCapture::GetError() const
{
    return error_;
}

} // namespace eighty

#else // !_WIN32

// =========================================================================
// Non-Windows stubs
// =========================================================================

#include <spdlog/spdlog.h>

namespace eighty
{

WasapiCapture::WasapiCapture()  = default;
WasapiCapture::~WasapiCapture() = default;

bool WasapiCapture::IsAvailable() const
{
    return false;
}

std::vector<AudioDevice> WasapiCapture::EnumerateDevices() const
{
    return {};
}

bool WasapiCapture::Start(int /*deviceIndex*/, int /*sampleRate*/)
{
    spdlog::warn("WASAPI not available on this platform");
    return false;
}

void WasapiCapture::Stop() {}

bool WasapiCapture::IsCapturing() const
{
    return false;
}

size_t WasapiCapture::ReadSamples(std::vector<int16_t>& out, size_t /*maxSamples*/)
{
    out.clear();
    return 0;
}

AudioCaptureInfo WasapiCapture::GetInfo() const
{
    AudioCaptureInfo info;
    info.backendName = "WASAPI";
    info.state       = AudioBackendState::Unavailable;
    info.error       = "WASAPI not available on this platform";
    return info;
}

std::string WasapiCapture::GetError() const
{
    return error_;
}

} // namespace eighty

#endif // _WIN32
