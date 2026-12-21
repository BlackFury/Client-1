#include "pch.h"
#include <windows.h>
#include <stdio.h>
#include "c2.h"
#include "Database2.h"
#include "PowerDebug.h"
#include "App.h"
#include "Global.h"
#include "LocalString.h"
#include "MacroHandler.h"
#include "RustResourceIndex.h"
#include "RenderLaunch.h"
#include <new>

extern UserCustom Custom;

VSBDataBase ug_Database2_44444;

VSBDataBase::VSBDataBase(void) {
   boIndexLoad = FALSE;
   qwOffset = 0;
   dwNbIndex = 0;
	InitializeCriticalSection( &csThreadLock );
}

VSBDataBase::~VSBDataBase(void)
{
    if (m_nativeCache.Valid())
    {
        T5cCacheStats stats = {};
        if (m_nativeCache.Stats(stats))
        {
            char trace[256] = {};
            _snprintf_s(trace, sizeof(trace), _TRUNCATE,
                "Rust VSB cache shutdown: acquired=%llu released=%llu cancelled=%llu published=%llu evicted=%llu live_refs=%llu resident=%llu",
                static_cast<unsigned long long>(stats.acquisitions),
                static_cast<unsigned long long>(stats.releases),
                static_cast<unsigned long long>(stats.cancellations),
                static_cast<unsigned long long>(stats.publications),
                static_cast<unsigned long long>(stats.evictions),
                static_cast<unsigned long long>(stats.references),
                static_cast<unsigned long long>(stats.resident));
            t5c::render::TraceRenderLaunch("resource-cache", trace);
        }
        for (size_t i = 0; i < dwNbIndex; ++i)
            while (void* object = m_nativeCache.Take(i, true))
                delete static_cast<LPVSBINFO>(object);
        m_nativeCache.Reset();
    }
    m_resourceIndex.Reset();
    lpbDataBuffer.Release();
    DeleteCriticalSection(&csThreadLock);
}

void VSBDataBase::Release(int dwIndexPos)
{
    // Recursive when the existing sound filter already owns this lock.
    EnterCriticalSection(&csThreadLock);
    if (dwIndexPos >= 0 && static_cast<DWORD>(dwIndexPos) < dwNbIndex &&
        m_nativeCache.Release(static_cast<size_t>(dwIndexPos)))
    {
        while (void* object = m_nativeCache.Take(static_cast<size_t>(dwIndexPos)))
            delete static_cast<LPVSBINFO>(object);
    }
    LeaveCriticalSection(&csThreadLock);
}

void VSBDataBase::LoadIndex(void) {
    // Lazy one-shot initialization, as before. Rust reads the encrypted
    // index directly through the same file handle used later for PCM chunks.
    if (boIndexLoad)
        return;
    boIndexLoad = TRUE;
    if (!lpbDataBuffer.Create("gamefiles\\T4CGameFile.vsb"))
    {
        t5c::render::TraceRenderLaunch("resource-index", "VSB archive unavailable");
        return;
    }
    T5cResourceIndex index(lpbDataBuffer.ReadVsbIndex());
    if (!index.Valid() || !index.Count() || !index.PrepareLookup())
    {
        t5c::render::TraceRenderLaunch("resource-index", "Rust VSB index rejected");
        lpbDataBuffer.Release();
        return;
    }
    T5cResourceCache cache(index.Count());
    if (!cache.Valid())
    {
        t5c::render::TraceRenderLaunch("resource-cache", "Rust VSB cache allocation failed");
        lpbDataBuffer.Release();
        return;
    }
    // Rust retains sound names and metadata; no second C++ index array.
    m_nativeCache.Swap(cache);
    dwNbIndex = static_cast<DWORD>(index.Count());
    qwOffset = index.VsbEnd();
    m_resourceIndex.Swap(index);
    char trace[128] = {};
    _snprintf_s(trace, sizeof(trace), _TRUNCATE, "Rust VSB index parsed: %u records, %u unique IDs (Rust lookup active)",
        static_cast<unsigned>(dwNbIndex), static_cast<unsigned>(m_resourceIndex.Unique()));
    t5c::render::TraceRenderLaunch("resource-index", trace);
    _snprintf_s(trace, sizeof(trace), _TRUNCATE, "Rust VSB cache ready: %u slots", static_cast<unsigned>(dwNbIndex));
    t5c::render::TraceRenderLaunch("resource-cache", trace);
}

DWORD VSBDataBase::LoadWave(LPTSTR lpszID, LPVSBINFO *lplpvsbInfo)
{
    if (!lplpvsbInfo) return 0xFFFFFFFF;
    *lplpvsbInfo = NULL;
    if (!lpszID) return 0xFFFFFFFF;
    EnterCriticalSection(&csThreadLock);
    if (!boIndexLoad) LoadIndex();

    const size_t ordinal = m_resourceIndex.Find(lpszID);
    T5cSoundIndexEntry entry;
    void* current = NULL;
    if (ordinal >= dwNbIndex || !m_resourceIndex.Get(ordinal, entry) ||
        entry.offset == 0xFFFFFFFF || !m_nativeCache.Acquire(ordinal, current))
    {
        LeaveCriticalSection(&csThreadLock);
        LOG << "Error With Sound ID : " << lpszID << ".\r\n";
        return 0xFFFFFFFF;
    }

    LPVSBINFO info = static_cast<LPVSBINFO>(current);
    if (!info)
    {
        info = new (std::nothrow) VSBINFO;
        if (info)
        {
            info->wHertz = entry.rate;
            info->bBits = entry.bits;
            info->dwSize = entry.size;
        }
        if (!info || !m_nativeCache.Publish(ordinal, info))
        {
            delete info;
            m_nativeCache.Cancel(ordinal);
            LeaveCriticalSection(&csThreadLock);
            return 0xFFFFFFFF;
        }
        qwOffset = entry.offset;
    }
    *lplpvsbInfo = info;
    LeaveCriticalSection(&csThreadLock);
    return static_cast<DWORD>(ordinal);
}

DWORD VSBDataBase::LoadChunck( 
 DWORD dwIdxPos,
 LPVSBINFO *lplpvsbInfo,  // Ptr of a CV2Sprite Type
 DWORD dwOffLoad,
 DWORD dwMaxLoad,
 LPBYTE lpBuffer
) {
   EnterCriticalSection( &csThreadLock );
	
   T5cSoundIndexEntry entry;
   if (dwIdxPos >= dwNbIndex || !m_resourceIndex.Get(dwIdxPos, entry) ||
       dwOffLoad > entry.size || dwMaxLoad > entry.size - dwOffLoad)
   {
      LeaveCriticalSection(&csThreadLock);
      return 0xFFFFFFFF;
   }
   qwOffset = static_cast<QWORD>(entry.offset) + dwOffLoad;
   GetFromBuffer3(lpBuffer, dwMaxLoad);

	LeaveCriticalSection( &csThreadLock );

   return dwIdxPos;
}

      
      

