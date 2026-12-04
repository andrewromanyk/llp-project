#include "audio_device.hpp"

#include <windows.h>
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <objbase.h>

#include <atomic>
#include <thread>

struct AudioDevice::Impl {
    // Audio parameters
    uint32_t sample_rate = 48000;
    size_t buffer_frames = AUDIO_BLOCK_FRAMES;
    UINT32 endpoint_buffer_frames = 0;

    // Audiostream
    std::atomic<bool> running{false};
    std::thread audio_thread;

    // WASAPI
    HANDLE audio_event = nullptr;
    IAudioClient* audio_client = nullptr;

    bool com_initialized = false;
};

AudioDevice::AudioDevice() : impl_(std::make_unique<Impl>()) {}

AudioDevice::~AudioDevice() {
    stop();
}

bool AudioDevice::init(uint32_t sample_rate, size_t buffer_frames) {
    impl_->sample_rate = sample_rate;
    impl_->buffer_frames = buffer_frames;

    // Launch COM
    HRESULT hr = CoInitialize(nullptr);
    if (FAILED(hr))
        return false;

    impl_->com_initialized = true;

    // Find audio device
    IMMDeviceEnumerator* list = nullptr;
    hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&list));
    if (FAILED(hr)) {
        stop();
        return false;
    }

    IMMDevice* speakers = nullptr;
    hr = list->GetDefaultAudioEndpoint(eRender, eConsole, &speakers);

    list->Release();
    if (FAILED(hr)) {
        stop();
        return false;
    }

    // Get WASAPI audio client
    IAudioClient* client = nullptr;
    hr = speakers->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&client));
    speakers->Release();

    impl_->audio_client = client;
    if (FAILED(hr)) {
        stop();
        return false;
    }

    // Sound format
    WAVEFORMATEX format{};
    format.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
    format.nChannels = 2;
    format.nSamplesPerSec = sample_rate;
    format.wBitsPerSample = 32;
    format.nBlockAlign = format.nChannels * (format.wBitsPerSample / 8);
    format.nAvgBytesPerSec = format.nSamplesPerSec * format.nBlockAlign;

    // Initialize client
    hr = impl_->audio_client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK, 0, 0, &format, nullptr);
    if (FAILED(hr)) {
        stop();
        return false;
    }

    // Get buffer size
    UINT32 actual_buffer_frames = 0;
    hr = impl_->audio_client->GetBufferSize(&actual_buffer_frames);
    if (FAILED(hr)) {
        stop();
        return false;
    }
    impl_->endpoint_buffer_frames = actual_buffer_frames;

    // Buffer readiness event
    impl_->audio_event = CreateEvent(nullptr, FALSE, FALSE, nullptr);
    if (!impl_->audio_event) {
        stop();
        return false;
    }

    hr = impl_->audio_client->SetEventHandle(impl_->audio_event);
    if (FAILED(hr)) {
        stop();
        return false;
    }

    return true;
}

void AudioDevice::start(rigtorp::SPSCQueue<AudioEvent>& audio_in_queue, rigtorp::SPSCQueue<VisualEvent>& visual_out_queue) {
    // Get audio client from init to stream
    IStream* client_stream = nullptr;
    HRESULT hr = CoMarshalInterThreadInterfaceInStream(
        __uuidof(IAudioClient),
        impl_->audio_client,
        &client_stream
    );
    if (FAILED(hr))
        return;

    // Run the audio thread
    impl_->running.store(true, std::memory_order_release);
    impl_->audio_thread = std::thread(
        [this, &audio_in_queue, &visual_out_queue, client_stream]() {
            // Initialize COM for new thread
            HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            if (FAILED(hr)) {
                client_stream->Release();
                impl_->running.store(false, std::memory_order_release);
                return;
            }
            
            // Get audio client from stream
            IAudioClient* audio_client = nullptr;
            hr = CoGetInterfaceAndReleaseStream(
                client_stream,
                IID_PPV_ARGS(&audio_client)
            );
            if (FAILED(hr)) {
                impl_->running.store(false, std::memory_order_release);
                CoUninitialize();
                return;
            }

            // Get interface for writing audio
            IAudioRenderClient* render_client = nullptr;
            hr = audio_client->GetService(IID_PPV_ARGS(&render_client));
            if (FAILED(hr)) {
                audio_client->Release();
                impl_->running.store(false, std::memory_order_release);
                CoUninitialize();
                return;
            }

            // Initially fill the buffer with silence
            BYTE* initial_buffer = nullptr;
            hr = render_client->GetBuffer(
                impl_->endpoint_buffer_frames,
                &initial_buffer
            );
            if (SUCCEEDED(hr)) {
                hr = render_client->ReleaseBuffer(
                    impl_->endpoint_buffer_frames,
                    AUDCLNT_BUFFERFLAGS_SILENT
                );
            }

            // Start audio output
            if (SUCCEEDED(hr))
                hr = audio_client->Start();

            if (FAILED(hr)) {
                render_client->Release();
                audio_client->Release();
                impl_->running.store(false, std::memory_order_release);
                CoUninitialize();
                return;
            }

            // CUrrent audio block
            AudioEvent current_event{};
            size_t current_frame = 0;
            bool has_current_event = false;

            while (impl_->running.load(std::memory_order_acquire)) {
                // Wait for an event for filling the buffer 
                WaitForSingleObject(impl_->audio_event, INFINITE);

                // Exit in case of a stop command
                if (!impl_->running.load(std::memory_order_acquire)) {
                    break;
                }

                // Space left in a buffer
                UINT32 padding = 0;
                hr = audio_client->GetCurrentPadding(&padding);
                if (FAILED(hr)) {
                    impl_->running.store(false, std::memory_order_release);
                    break;
                }

                UINT32 frames_to_write = impl_->endpoint_buffer_frames - padding;
                if (frames_to_write == 0)
                    continue;
                
                // Get buffer part to write to
                BYTE* raw_buffer = nullptr;
                hr = render_client->GetBuffer(frames_to_write, &raw_buffer);
                if (FAILED(hr)) {
                    impl_->running.store(false, std::memory_order_release);
                    break;
                }

                float* output = reinterpret_cast<float*>(raw_buffer); 

                // Move audio blocks from queue to WASAPI buffer
                for (UINT32 i = 0; i < frames_to_write; ++i) {
                    // Take a new block from queue
                    if (!has_current_event) {
                        if (audio_in_queue.try_pop(current_event)) {
                            current_frame = 0;
                            has_current_event = true;

                            // Send the block to UI
                            (void)visual_out_queue.try_push(
                                VisualEvent{current_event.frames}
                            );
                        } else {
                            // If no data, play silence
                            output[i * 2] = 0.0f;
                            output[i * 2 + 1] = 0.0f;
                            continue;
                        }
                    }
                    
                    // Write left and right channels of the frame
                    output[i * 2] = current_event.frames[current_frame].left;
                    output[i * 2 + 1] = current_event.frames[current_frame].right;

                    ++current_frame;

                    // Go to the next block
                    if (current_frame == AUDIO_BLOCK_FRAMES) {
                        current_frame = 0;
                        has_current_event = false;
                    }
                }

                // Tell WASAPI the data was written
                hr = render_client->ReleaseBuffer(frames_to_write, 0);
                if (FAILED(hr)) {
                    impl_->running.store(false, std::memory_order_release);
                    break;
                }
            }

            // Stop the output and free interfaces
            audio_client->Stop();
            render_client->Release();
            audio_client->Release();

            // Uninitialize com
            CoUninitialize();
        }
    );
}

void AudioDevice::stop() {
    // Send a signal to stop the audio thread
    impl_->running.store(false, std::memory_order_release);

    // Wake up the thread
    if (impl_->audio_event) {
        SetEvent(impl_->audio_event);
    }

    // Join the thread
    if (impl_->audio_thread.joinable()) {
        impl_->audio_thread.join();
    }

    // Free the audio client
    if (impl_->audio_client) {
        impl_->audio_client->Release();
        impl_->audio_client = nullptr;
    }

    // Close audio handle
    if (impl_->audio_event) {
        CloseHandle(impl_->audio_event);
        impl_->audio_event = nullptr;
    }

    // Uninitialize com
    if (impl_->com_initialized) {
        CoUninitialize();
        impl_->com_initialized = false;
    }
}

uint32_t AudioDevice::get_sample_rate() const {
    return impl_ ? impl_->sample_rate : 0;
}

size_t AudioDevice::get_buffer_frames() const {
    return impl_ ? impl_->buffer_frames : 0;
}
