using NAudio.CoreAudioApi;
using NAudio.Wave;
using System.Runtime.InteropServices;

namespace G321Studio;

internal sealed class LightspeedVoice : IDisposable
{
    private const int InputRate = 16000;
    private const int OutputRate = 48000;
    private const int Upsampling = OutputRate / InputRate;
    private const int QueueAllowanceFrames = OutputRate / 500;
    private const int StartupTimeout = 300;
    private const int ApoHandshakeTimeout = 150;
    private static readonly Guid FloatFormat = new("00000003-0000-0010-8000-00AA00389B71");

    private readonly ManualResetEvent stop = new(false);
    private readonly TaskCompletionSource<bool> started = new(TaskCreationOptions.RunContinuationsAsynchronously);
    private readonly Thread worker;

    private LightspeedVoice(string inputId, string outputId, Func<float> gain, Action<Exception> onFailure)
    {
        worker = new Thread(() => Run(inputId, outputId, gain, onFailure))
        {
            IsBackground = true,
            Name = "G321 LIGHTSPEED voice monitor"
        };
        try
        {
            worker.SetApartmentState(ApartmentState.MTA);
            worker.Start();
        }
        catch
        {
            stop.Dispose();
            throw;
        }
    }

    public static LightspeedVoice? TryStart(string inputId, string outputId,
        Func<float> gain, Action<Exception> onFailure)
    {
        var route = new LightspeedVoice(inputId, outputId, gain, onFailure);
        if (route.started.Task.GetAwaiter().GetResult())
            return route;
        route.Dispose();
        return null;
    }

    private void Run(string inputId, string outputId, Func<float> gain, Action<Exception> onFailure)
    {
        try
        {
            using var devices = new MMDeviceEnumerator();
            using var input = devices.GetDevice(inputId);
            using var output = devices.GetDevice(outputId);
            using var captureReady = new AutoResetEvent(false);
            using var renderReady = new AutoResetEvent(false);
            using var capture = input.AudioClient;
            using var render = output.AudioClient;
            var inputFormat = capture.MixFormat;
            var outputFormat = render.MixFormat;
            if (!IsFloat(inputFormat, InputRate, 1) || !IsFloat(outputFormat, OutputRate, 2))
                return;

            Initialize(capture, inputFormat, captureReady);
            Initialize(render, outputFormat, renderReady);
            int periodFrames = (int)Math.Ceiling(render.DefaultDevicePeriod * (double)OutputRate / TimeSpan.TicksPerSecond);
            if (periodFrames <= 0 || periodFrames > render.BufferSize)
                return;

            var source = capture.AudioCaptureClient;
            var sink = render.AudioRenderClient;
            var captured = new float[capture.BufferSize];
            var stereo = new float[Math.Max(periodFrames, VoiceApoWriter.MaxFrames) * 2];
            var samples = new SpeechFrames(Math.Max(periodFrames, OutputRate / 100) + QueueAllowanceFrames);
            WaitHandle[] events = [stop, captureReady, renderReady];
            bool capturing = false;
            bool rendering = false;
            VoiceApoWriter? apo = null;
            AudioEndpointVolume? endpointVolume = null;
            SimpleAudioVolume? sessionVolume = null;
            IntPtr priority = VoicePlayback.EnterAudioThread();
            try
            {
                try
                {
                    if (VoiceApoWriter.MappingFor(output) is { } map &&
                        TryGetVolumes(output, out endpointVolume, out sessionVolume))
                    {
                        WriteKeepAlive(render, sink, stereo, periodFrames);
                        render.Start();
                        rendering = true;
                        apo = ConnectEffect(map, render, sink, stereo, periodFrames, renderReady);
                        if (apo is null)
                        {
                            render.Stop();
                            rendering = false;
                            render.Reset();
                        }
                    }

                    capture.Start();
                    capturing = true;
                    if (apo is not null)
                        started.TrySetResult(true);
                    long startupDeadline = Environment.TickCount64 + StartupTimeout;
                    while (WaitHandle.WaitAny(events, 10) != 0)
                    {
                        // Capture first on either signal, so a ready packet can make this render period.
                        ReadCapture(source, captured, samples);
                        if (apo is not null)
                        {
                            float sessionLevel = sessionVolume!.Mute ? 0 : sessionVolume.Volume;
                            bool muted = sessionLevel == 0 || endpointVolume!.Mute ||
                                endpointVolume.MasterVolumeLevelScalar == 0;
                            if (!apo.HasStoppedReceiving(muted))
                            {
                                int ready = Math.Min(samples.Count, VoiceApoWriter.MaxFrames);
                                if (ready > 0)
                                {
                                    samples.ReadStereo(stereo, ready, muted ? 0 : gain() * sessionLevel);
                                    apo.Publish(stereo, ready);
                                }
                                WriteKeepAlive(render, sink, stereo, periodFrames);
                                continue;
                            }

                            apo.Dispose();
                            apo = null;
                        }
                        if (!rendering && samples.Count < periodFrames)
                        {
                            if (Environment.TickCount64 >= startupDeadline)
                                return;
                            continue;
                        }

                        int frames = Math.Min(periodFrames - render.CurrentPadding, samples.Count);
                        if (frames <= 0)
                            continue;
                        samples.ReadStereo(stereo, frames, gain());
                        WriteRender(sink, stereo, frames);
                        if (!rendering)
                        {
                            render.Start();
                            rendering = true;
                            started.TrySetResult(true);
                        }
                    }
                }
                finally
                {
                    try
                    {
                        apo?.Dispose();
                    }
                    finally
                    {
                        try
                        {
                            if (rendering)
                                render.Stop();
                        }
                        finally
                        {
                            if (capturing)
                                capture.Stop();
                        }
                    }
                }
            }
            finally
            {
                VoicePlayback.ExitAudioThread(priority);
            }
        }
        catch (Exception error)
        {
            if (started.Task.IsCompletedSuccessfully && !stop.WaitOne(0))
                onFailure(error);
        }
        finally
        {
            started.TrySetResult(false);
        }
    }

    private static bool IsFloat(WaveFormat format, int rate, int channels) =>
        format.SampleRate == rate && format.Channels == channels && format.BitsPerSample == 32 &&
        (format.Encoding == WaveFormatEncoding.IeeeFloat ||
            format is WaveFormatExtensible extended && extended.SubFormat == FloatFormat);

    private static void Initialize(AudioClient client, WaveFormat format, AutoResetEvent ready)
    {
        client.Initialize(AudioClientShareMode.Shared, AudioClientStreamFlags.EventCallback, 0, 0, format, Guid.Empty);
        client.SetEventHandle(ready.SafeWaitHandle.DangerousGetHandle());
    }

    private static void ReadCapture(AudioCaptureClient source, float[] data, SpeechFrames samples)
    {
        while (source.GetNextPacketSize() > 0)
        {
            IntPtr packet = source.GetBuffer(out int frames, out AudioClientBufferFlags flags);
            try
            {
                if (frames > data.Length)
                    throw new InvalidOperationException("Capture packet exceeded the audio buffer.");
                if ((flags & AudioClientBufferFlags.Silent) != 0)
                    Array.Clear(data, 0, frames);
                else
                    Marshal.Copy(packet, data, 0, frames);
                samples.Add(data.AsSpan(0, frames));
            }
            finally
            {
                source.ReleaseBuffer(frames);
            }
        }
    }

    private static void WriteRender(AudioRenderClient sink, float[] stereo, int frames)
    {
        IntPtr destination = sink.GetBuffer(frames);
        var flags = AudioClientBufferFlags.Silent;
        try
        {
            Marshal.Copy(stereo, 0, destination, frames * 2);
            flags = AudioClientBufferFlags.None;
        }
        finally
        {
            sink.ReleaseBuffer(frames, flags);
        }
    }

    private static void WriteKeepAlive(AudioClient render, AudioRenderClient sink, float[] stereo, int periodFrames)
    {
        int frames = periodFrames - render.CurrentPadding;
        if (frames <= 0)
            return;
        Array.Clear(stereo, 0, frames * 2);
        // A negligible nonzero sample keeps the Windows effects graph processing when other apps are idle.
        stereo[0] = 1e-8f;
        WriteRender(sink, stereo, frames);
    }

    private static bool TryGetVolumes(MMDevice output, out AudioEndpointVolume? endpoint, out SimpleAudioVolume? session)
    {
        endpoint = null;
        session = null;
        try
        {
            endpoint = output.AudioEndpointVolume;
            const EEndpointHardwareSupport required = EEndpointHardwareSupport.Volume | EEndpointHardwareSupport.Mute;
            if ((endpoint.HardwareSupport & required) != required)
                return false;
            // Hardware master volume still applies after the EFX. The shared session's volume is software.
            session = output.AudioSessionManager.SimpleAudioVolume;
            return true;
        }
        catch (COMException)
        {
            return false;
        }
    }

    private VoiceApoWriter? ConnectEffect(string name, AudioClient render, AudioRenderClient sink,
        float[] stereo, int periodFrames, AutoResetEvent renderReady)
    {
        VoiceApoWriter? writer = null;
        long deadline = Environment.TickCount64 + ApoHandshakeTimeout;
        WaitHandle[] events = [stop, renderReady];
        try
        {
            do
            {
                if (writer is null)
                {
                    writer = VoiceApoWriter.TryOpen(name);
                    writer?.Publish(stereo, 0);
                }
                if (writer?.Acknowledged == true)
                {
                    var connected = writer;
                    writer = null;
                    return connected;
                }
                WriteKeepAlive(render, sink, stereo, periodFrames);
            } while (Environment.TickCount64 < deadline && WaitHandle.WaitAny(events, 10) != 0);
            return null;
        }
        finally
        {
            writer?.Dispose();
        }
    }

    public void Dispose()
    {
        stop.Set();
        worker.Join();
        stop.Dispose();
    }

    private sealed class SpeechFrames(int capacity)
    {
        private const int Taps = 16;
        private static readonly float[,] Coefficients = CreateCoefficients();
        private readonly float[] input = new float[Taps];
        private readonly float[] queue = new float[capacity];
        private int history, first, count;

        public int Count => count;

        public void Add(ReadOnlySpan<float> samples)
        {
            foreach (float sample in samples)
            {
                history = (history + 1) % Taps;
                input[history] = sample;
                for (int phase = 0; phase < Upsampling; phase++)
                {
                    float result = 0;
                    for (int tap = 0; tap < Taps; tap++)
                        result += Coefficients[phase, tap] * input[(history - tap + Taps) % Taps];
                    if (count == queue.Length)
                    {
                        first = (first + 1) % queue.Length;
                        count--;
                    }
                    queue[(first + count) % queue.Length] = result;
                    count++;
                }
            }
        }

        public void ReadStereo(float[] destination, int frames, float gain)
        {
            for (int i = 0; i < frames; i++)
            {
                float sample = Math.Clamp(queue[(first + i) % queue.Length] * gain, -1f, 1f);
                destination[2 * i] = destination[2 * i + 1] = sample;
            }
            first = (first + frames) % queue.Length;
            count -= frames;
        }

        private static float[,] CreateCoefficients()
        {
            // Blackman-windowed sinc interpolation, about half a millisecond of group delay.
            var coefficients = new float[Upsampling, Taps];
            for (int phase = 0; phase < Upsampling; phase++)
            {
                double sum = 0;
                for (int tap = 0; tap < Taps; tap++)
                {
                    double x = Math.PI * (tap - (Taps - 1) / 2.0 + phase / (double)Upsampling);
                    double angle = 2 * Math.PI * tap / (Taps - 1);
                    double window = 0.42 - 0.5 * Math.Cos(angle) + 0.08 * Math.Cos(2 * angle);
                    double coefficient = window * (x == 0 ? 1 : Math.Sin(x) / x);
                    coefficients[phase, tap] = (float)coefficient;
                    sum += coefficient;
                }
                for (int tap = 0; tap < Taps; tap++)
                    coefficients[phase, tap] /= (float)sum;
            }
            return coefficients;
        }
    }
}
