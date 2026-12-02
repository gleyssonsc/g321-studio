#pragma once

#include <windows.h>
#include <sddl.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cwchar>
#include <new>

namespace g321
{
class VoiceTransport
{
    static constexpr wchar_t registryKey[] = L"SOFTWARE\\G321Studio\\AudioEffect";
    static constexpr wchar_t mappingPrefix[] = L"Global\\G321Studio.Voice.";
    static constexpr std::uint32_t magic = 0x314D5633;
    static constexpr std::size_t capacity = 1024;
    static constexpr std::uint64_t expiryMilliseconds = 60;

    // Keep the offsets in sync with the managed producer.
    struct Mailbox
    {
        std::uint32_t signature;
        std::uint32_t revision;
        std::uint32_t count;
        std::uint32_t consumed;
        std::uint32_t samples[capacity];
        std::uint64_t publishedMilliseconds;
    };

    static_assert(offsetof(Mailbox, samples) == 16);
    static_assert(offsetof(Mailbox, publishedMilliseconds) == 4112);
    static_assert(sizeof(Mailbox) == 4120);
    static_assert(std::atomic_ref<std::uint32_t>::is_always_lock_free);
    static_assert(std::atomic_ref<std::uint64_t>::is_always_lock_free);

    HANDLE mapping = nullptr;
    Mailbox* shared = nullptr;
    std::array<float, capacity> snapshot{};

public:
    VoiceTransport() = default;
    ~VoiceTransport() { close(); }
    VoiceTransport(const VoiceTransport&) = delete;
    VoiceTransport& operator=(const VoiceTransport&) = delete;

    static bool matchesEndpoint(IPropertyStore* properties)
    {
        wchar_t expected[40]{};
        if (!properties || !readString(L"Endpoint", expected, sizeof(expected)))
            return false;

        constexpr PROPERTYKEY endpointGuid{
            {0x1da5d803, 0xd492, 0x4edd, {0x8c, 0x23, 0xe0, 0xc0, 0xff, 0xee, 0x7f, 0x0e}}, 4};
        PROPVARIANT value{};
        const auto result = properties->GetValue(endpointGuid, &value);
        const bool matches = SUCCEEDED(result) && value.vt == VT_LPWSTR && value.pwszVal &&
            CompareStringOrdinal(value.pwszVal, -1, expected, -1, TRUE) == CSTR_EQUAL;
        PropVariantClear(&value);
        return matches;
    }

    static bool matchesEndpoint(IMMDeviceCollection* devices)
    {
        UINT count = 0;
        IMMDevice* endpoint = nullptr;
        if (!devices || FAILED(devices->GetCount(&count)) || !count ||
            FAILED(devices->Item(count - 1, &endpoint)))
            return false;
        IPropertyStore* properties = nullptr;
        const bool matches = SUCCEEDED(endpoint->OpenPropertyStore(STGM_READ, &properties)) &&
            matchesEndpoint(properties);
        if (properties)
            properties->Release();
        endpoint->Release();
        return matches;
    }

    void open()
    {
        if (!isAudioService())
            return;

        wchar_t id[37]{};
        wchar_t owner[192]{};
        if (!readString(L"VoiceMapId", id, sizeof(id)) || !isGuidName(id) ||
            !readString(L"VoiceOwnerSid", owner, sizeof(owner)) || !isUserSid(owner))
            return;

        wchar_t security[360]{};
        constexpr wchar_t access[] =
            L"D:P(A;;0x000F001F;;;SY)(A;;0x000F001F;;;LS)(A;;0x00020006;;;%ls)S:(ML;;NW;;;ME)";
        if (std::swprintf(security, std::size(security), access, owner) < 0)
            return;
        PSECURITY_DESCRIPTOR descriptor = nullptr;
        if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(security, SDDL_REVISION_1, &descriptor, nullptr))
            return;

        wchar_t name[std::size(mappingPrefix) + std::size(id)]{};
        std::swprintf(name, std::size(name), L"%ls%ls", mappingPrefix, id);
        SECURITY_ATTRIBUTES attributes{sizeof(SECURITY_ATTRIBUTES), descriptor, FALSE};
        SetLastError(ERROR_SUCCESS);
        const auto handle = CreateFileMappingW(INVALID_HANDLE_VALUE, &attributes, PAGE_READWRITE,
            0, sizeof(Mailbox), name);
        const auto error = GetLastError();
        LocalFree(descriptor);
        if (!handle)
            return;

        // A stale publisher or another audio graph must never supply a mapping to a new reader.
        if (error == ERROR_ALREADY_EXISTS)
        {
            CloseHandle(handle);
            return;
        }

        void* view = MapViewOfFile(handle, FILE_MAP_WRITE, 0, 0, sizeof(Mailbox));
        if (!view)
        {
            CloseHandle(handle);
            return;
        }
        if (!VirtualLock(view, sizeof(Mailbox)))
        {
            UnmapViewOfFile(view);
            CloseHandle(handle);
            return;
        }

        mapping = handle;
        shared = new (view) Mailbox{};
        atomic(shared->signature).store(magic);
    }

    void close()
    {
        if (shared)
        {
            atomic(shared->signature).store(0);
            VirtualUnlock(shared, sizeof(Mailbox));
            UnmapViewOfFile(shared);
            shared = nullptr;
        }
        if (mapping)
        {
            CloseHandle(mapping);
            mapping = nullptr;
        }
    }

    std::size_t read(std::size_t frames)
    {
        if (!frames || !shared || atomic(shared->signature).load() != magic)
            return 0;

        const auto revision = atomic(shared->revision).load();
        if (revision == 0 || (revision & 1) || revision == atomic(shared->consumed).load())
            return 0;

        const auto count = atomic(shared->count).load();
        if (count > capacity)
            return 0;
        const auto published = atomic(shared->publishedMilliseconds).load();
        const auto copied = std::min<std::size_t>(count, frames);
        const auto first = count - copied;
        for (std::size_t frame = 0; frame < copied; ++frame)
        {
            const auto value = std::bit_cast<float>(atomic(shared->samples[first + frame]).load());
            snapshot[frame] = std::isfinite(value) ? std::clamp(value, -1.f, 1.f) : 0.f;
        }

        std::atomic_thread_fence(std::memory_order_seq_cst);
        if (atomic(shared->revision).load() != revision)
            return 0;
        if (count)
        {
            const auto now = GetTickCount64();
            if (published > now || now - published > expiryMilliseconds)
                return 0;
        }
        atomic(shared->consumed).store(revision);
        return copied;
    }

    float operator[](std::size_t frame) const { return snapshot[frame]; }

private:
    template<typename T>
    static std::atomic_ref<T> atomic(T& value)
    {
        return std::atomic_ref<T>(value);
    }

    static bool readString(const wchar_t* name, wchar_t* result, DWORD size)
    {
        return RegGetValueW(HKEY_LOCAL_MACHINE, registryKey, name, RRF_RT_REG_SZ | RRF_SUBKEY_WOW6464KEY,
            nullptr, result, &size) == ERROR_SUCCESS && result[0] != L'\0';
    }

    static bool isGuidName(const wchar_t* id)
    {
        if (std::wcslen(id) != 36)
            return false;
        for (std::size_t i = 0; i < 36; ++i)
        {
            const auto c = id[i];
            if (i == 8 || i == 13 || i == 18 || i == 23)
            {
                if (c != L'-')
                    return false;
            }
            else if (!((c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f')))
                return false;
        }
        return true;
    }

    static bool isUserSid(const wchar_t* value)
    {
        if (std::wcsncmp(value, L"S-1-5-21-", 9) != 0 && std::wcsncmp(value, L"S-1-12-1-", 9) != 0)
            return false;

        PSID sid = nullptr;
        if (!ConvertStringSidToSidW(value, &sid))
            return false;
        wchar_t* canonical = nullptr;
        const bool valid = ConvertSidToStringSidW(sid, &canonical) && std::wcscmp(value, canonical) == 0;
        LocalFree(canonical);
        LocalFree(sid);
        return valid;
    }

    static bool isAudioService()
    {
        HANDLE token = nullptr;
        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
            return false;
        alignas(TOKEN_USER) BYTE buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE]{};
        DWORD size = 0;
        const bool found = GetTokenInformation(token, TokenUser, buffer, sizeof(buffer), &size) != FALSE;
        CloseHandle(token);
        if (!found)
            return false;
        const auto user = reinterpret_cast<const TOKEN_USER*>(buffer)->User.Sid;
        return IsWellKnownSid(user, WinLocalSystemSid) || IsWellKnownSid(user, WinLocalServiceSid);
    }
};
}
