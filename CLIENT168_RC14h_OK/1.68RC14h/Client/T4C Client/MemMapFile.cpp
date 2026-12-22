#include <windows.h>
#include "MemMapFile.h"
#include "App.h"
#include "RenderLaunch.h"
#include "RustArchive.h"
#include "RustResourceIndex.h"
#include "RustSpriteResource.h"
#include <stdint.h>

MemMapFile::MemMapFile(void)
    : m_archive(NULL), m_qwFileSize(0), m_dwRelativeOffset(0), m_bXOR(true)
{
}

MemMapFile::~MemMapFile(void)
{
    Release();
}

bool MemMapFile::Create(LPTSTR FileName, bool bXOR)
{
    Release();
    if (!FileName || !*FileName)
        return false;

    // Existing filenames are narrow Windows paths. Preserve their system
    // code-page interpretation before passing UTF-16 to Rust.
    wchar_t path[MAX_PATH] = {};
    const int count = MultiByteToWideChar(CP_ACP, 0, FileName, -1, path, MAX_PATH);
    if (count <= 1)
        return false;

    uint64_t physicalSize = 0;
    m_archive = t5c_archive_open(reinterpret_cast<const uint16_t*>(path),
        static_cast<size_t>(count - 1), bXOR ? 1 : 0, &physicalSize);
    if (!m_archive)
        return false;
    m_qwFileSize = physicalSize;
    m_dwRelativeOffset = bXOR ? 0 : 4;
    m_bXOR = bXOR;
    return true;
}

void MemMapFile::Release(void)
{
    t5c_archive_close(m_archive);
    m_archive = NULL;
    m_qwFileSize = 0;
    m_dwRelativeOffset = 0;
}

bool MemMapFile::Contains(QWORD offset, DWORD size) const
{
    if (!m_archive || m_qwFileSize < m_dwRelativeOffset)
        return false;
    const QWORD logicalSize = m_qwFileSize - m_dwRelativeOffset;
    return offset <= logicalSize && size <= logicalSize - offset;
}

bool MemMapFile::TryRead(void* ptr, DWORD size, QWORD offset)
{
    if (!Contains(offset, size) || (size && !ptr))
        return false;
    if (!t5c_archive_read(m_archive, offset, static_cast<unsigned char*>(ptr), size))
        return false;

    if (size)
    {
        static volatile LONG tracedDda = 0;
        static volatile LONG tracedVsb = 0;
        volatile LONG* traced = m_bXOR ? &tracedVsb : &tracedDda;
        if (InterlockedCompareExchange(traced, 1, 0) == 0)
            t5c::render::TraceRenderLaunch("archive", m_bXOR
                ? "Rust VSB archive reader active (XOR)"
                : "Rust DDA archive reader active (4-byte header skipped)");
    }
    return true;
}

void MemMapFile::CpyMemory(void* ptr, DWORD size, QWORD offset)
{
    if (TryRead(ptr, size, offset))
        return;
    t5c::render::TraceRenderLaunch("archive", "Rust archive read failed");
    g_App.SetError(1, "Error in Database Index.");
    g_App.Close("Error in Database Index.");
}

void* MemMapFile::ReadVsbIndex()
{
    if (!m_archive || !m_bXOR)
        return NULL;
    return t5c_index_read_vsb(m_archive);
}


bool MemMapFile::ReadSpritePayload(QWORD offset, const T5cSpriteHeader& header,
    BYTE* output, size_t capacity, size_t& written)
{
    if (!m_archive || m_bXOR || !t5c_sprite_read_payload(m_archive, offset, &header, output, capacity, &written))
        return false;
    static volatile LONG traced = 0;
    if (InterlockedCompareExchange(&traced, 1, 0) == 0)
        t5c::render::TraceRenderLaunch("sprite", "Rust DDA sprite payload decoder active");
    return true;
}
