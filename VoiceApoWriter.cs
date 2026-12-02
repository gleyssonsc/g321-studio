using Microsoft.Win32;
using NAudio.CoreAudioApi;
using System.IO;
using System.IO.MemoryMappedFiles;
using System.Runtime.InteropServices;
using System.Security;

namespace G321Studio;

internal sealed class VoiceApoWriter : IDisposable
{
    public const int MaxFrames = 1024;
    private const uint Magic = 0x314D5633;
    private const int RevisionOffset = 4;
    private const int CountOffset = 8;
    private const int ConsumedOffset = 12;
    private const int SamplesOffset = 16;
    private const int TimestampOffset = SamplesOffset + MaxFrames * sizeof(float);
    private const int AckTimeoutMs = 250;
    private readonly MemoryMappedFile mapping;
    private readonly MemoryMappedViewAccessor view;
    private readonly Mutex ownership;
    private readonly float[] mono = new float[MaxFrames];
    private uint revision;
    private uint consumed;
    private long lastAck = Environment.TickCount64;

    private VoiceApoWriter(MemoryMappedFile mapping, MemoryMappedViewAccessor view, Mutex ownership)
    {
        this.mapping = mapping;
        this.view = view;
        this.ownership = ownership;
        revision = view.ReadUInt32(RevisionOffset) & ~1u;
        consumed = view.ReadUInt32(ConsumedOffset);
    }

    public static string? MappingFor(MMDevice output)
    {
        try
        {
            using var registry = RegistryKey.OpenBaseKey(RegistryHive.LocalMachine, RegistryView.Registry64);
            using var configuration = registry.OpenSubKey(@"SOFTWARE\G321Studio\AudioEffect");
            if (Guid.TryParse(configuration?.GetValue("VoiceMapId") as string, out Guid id) &&
                DirectEqualizer.For(new Endpoint(output.ID, output.FriendlyName))?.UsesStudioEffect == true)
                return $@"Global\G321Studio.Voice.{id:D}";
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException or SecurityException or COMException)
        {
            // The shared WASAPI route is available when the endpoint effect is unavailable.
        }
        return null;
    }

    public static VoiceApoWriter? TryOpen(string name)
    {
        MemoryMappedFile? mapping = null;
        MemoryMappedViewAccessor? view = null;
        Mutex? ownership = null;
        bool ownsWriter = false;
        try
        {
            mapping = MemoryMappedFile.OpenExisting(name, MemoryMappedFileRights.ReadWrite);
            view = mapping.CreateViewAccessor(0, TimestampOffset + sizeof(long));
            if (view.ReadUInt32(0) == Magic)
            {
                ownership = new Mutex(false, name + ".Writer");
                try
                {
                    ownsWriter = ownership.WaitOne(0);
                }
                catch (AbandonedMutexException)
                {
                    ownsWriter = true;
                }
                if (!ownsWriter)
                    return null;
                var writer = new VoiceApoWriter(mapping, view, ownership);
                mapping = null;
                view = null;
                ownership = null;
                ownsWriter = false;
                return writer;
            }
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException)
        {
            // The audio engine may still be starting or may be running without the Studio effect.
        }
        finally
        {
            view?.Dispose();
            mapping?.Dispose();
            if (ownsWriter)
                ownership?.ReleaseMutex();
            ownership?.Dispose();
        }
        return null;
    }

    public bool Acknowledged => view.ReadUInt32(ConsumedOffset) == revision;

    public bool HasStoppedReceiving(bool muted)
    {
        if (view.ReadUInt32(0) != Magic)
            return true;
        uint observed = view.ReadUInt32(ConsumedOffset);
        long now = Environment.TickCount64;
        if (muted || observed != consumed || observed == revision)
        {
            consumed = observed;
            lastAck = now;
        }
        return now - lastAck >= AckTimeoutMs;
    }

    public void Publish(float[] stereo, int frames)
    {
        for (int i = 0; i < frames; i++)
            mono[i] = stereo[i * 2];
        Commit(frames, frames);
    }

    private void Commit(int frames, int writeLength)
    {
        view.Write(RevisionOffset, revision + 1);
        Thread.MemoryBarrier();
        if (writeLength > 0)
            view.WriteArray(SamplesOffset, mono, 0, writeLength);
        view.Write(CountOffset, frames);
        view.Write(TimestampOffset, Environment.TickCount64);
        Thread.MemoryBarrier();
        revision += 2;
        view.Write(RevisionOffset, revision);
    }

    public void Dispose()
    {
        try
        {
            Array.Clear(mono);
            Commit(0, mono.Length);
        }
        finally
        {
            view.Dispose();
            mapping.Dispose();
            ownership.ReleaseMutex();
            ownership.Dispose();
        }
    }
}
