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
   IndexInfo = NULL;
	InitializeCriticalSection( &csThreadLock );
}

VSBDataBase::~VSBDataBase(void) {
   DeleteCriticalSection( &csThreadLock );

	lpbDataBuffer.Release();

   if (IndexInfo) {
      for (UINT i = 0; i < dwNbIndex; i++) {
         if (IndexInfo[i].lpszID) 
         {
            delete[] IndexInfo[i].lpszID;
            IndexInfo[i].lpszID = NULL;
         }
         if (IndexInfo[i].lpvsbInfo)
         {
            delete IndexInfo[i].lpvsbInfo;
            IndexInfo[i].lpvsbInfo = NULL;
         }
      }
      delete [] IndexInfo;
      IndexInfo = NULL;
   }
}

void VSBDataBase::Release(int dwIndexPos) 
{
   if (!IndexInfo || dwIndexPos < 0 || static_cast<DWORD>(dwIndexPos) >= dwNbIndex)
      return;
   if (IndexInfo[dwIndexPos].dwCount)
      IndexInfo[dwIndexPos].dwCount--;

   if (!IndexInfo[dwIndexPos].dwCount && IndexInfo[dwIndexPos].lpvsbInfo)  
   {
      if (IndexInfo[dwIndexPos].lpvsbInfo) 
      {
         delete IndexInfo[dwIndexPos].lpvsbInfo;
         IndexInfo[dwIndexPos].lpvsbInfo = 0;
      }
   } 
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
    VSBINDEXINFO* entries = new (std::nothrow) VSBINDEXINFO[index.Count()]();
    if (!entries)
        return;
    for (size_t i = 0; i < index.Count(); ++i)
    {
        T5cSoundIndexEntry entry;
        if (index.Get(i, entry))
        {
            const size_t len = strlen(reinterpret_cast<const char*>(entry.name));
            entries[i].lpszID = new (std::nothrow) TCHAR[len + 1];
            if (entries[i].lpszID)
            {
                memcpy(entries[i].lpszID, entry.name, len + 1);
                entries[i].dwOffset = entry.offset;
                entries[i].dwSize = entry.size;
                entries[i].wHertz = entry.rate;
                entries[i].bBits = entry.bits;
                continue;
            }
        }
        // Never publish a partly constructed legacy cache.
        for (size_t j = 0; j <= i; ++j)
            delete[] entries[j].lpszID;
        delete[] entries;
        lpbDataBuffer.Release();
        return;
    }
    IndexInfo = entries;
    dwNbIndex = static_cast<DWORD>(index.Count());
    qwOffset = index.VsbEnd();
    m_resourceIndex.Swap(index);
    char trace[128] = {};
    _snprintf_s(trace, sizeof(trace), _TRUNCATE, "Rust VSB index parsed: %u records, %u unique IDs (Rust lookup active)",
        static_cast<unsigned>(dwNbIndex), static_cast<unsigned>(m_resourceIndex.Unique()));
    t5c::render::TraceRenderLaunch("resource-index", trace);
}

DWORD VSBDataBase::LoadWave( 
 LPTSTR    lpszID,	  // ID of the Object
 LPVSBINFO *lplpvsbInfo  // Ptr of a CV2Sprite Type
) {
	EnterCriticalSection( &csThreadLock );
	
	if (!boIndexLoad) LoadIndex();
    if (!lplpvsbInfo || !lpszID) {
        LeaveCriticalSection(&csThreadLock);
        return 0xFFFFFFFF;
    }
    *lplpvsbInfo = NULL;
	
    // Rust retains the first matching record's original ordinal.
    const size_t ordinal = m_resourceIndex.Find(lpszID);
    const DWORD dwIdxPos = static_cast<DWORD>(ordinal);
    const DWORD Offset = IndexInfo && ordinal < dwNbIndex
        ? IndexInfo[ordinal].dwOffset : 0xFFFFFFFF;

   if (Offset == 0xFFFFFFFF) {
	// Cannot find the Sprite ID
      LeaveCriticalSection( &csThreadLock );
		LOG << "Error With Sound ID : " << lpszID << ".\r\nDebug Info -----\r\n NbIndex [" << dwNbIndex << "] \r\n";
   	for (DWORD Index = 0; Index < dwNbIndex; Index++) {
         LOG << IndexInfo[Index].lpszID << "\r\n";
		}
      return 0xFFFFFFFF;
	}

   // Increment Usage Count
	IndexInfo[dwIdxPos].dwCount++;
	
	if (IndexInfo[dwIdxPos].lpvsbInfo) {
	// This Graphics is already loaded in memory.
		*lplpvsbInfo = IndexInfo[dwIdxPos].lpvsbInfo;
		LOG << "Get OLD Sound\r\n";
	} else {
      *lplpvsbInfo = new VSBINFO;

      qwOffset = Offset;

      (*lplpvsbInfo)->wHertz = IndexInfo[dwIdxPos].wHertz;
      (*lplpvsbInfo)->bBits = IndexInfo[dwIdxPos].bBits;
      (*lplpvsbInfo)->dwSize = IndexInfo[dwIdxPos].dwSize;
		IndexInfo[dwIdxPos].lpvsbInfo = *lplpvsbInfo;
   } 
	LeaveCriticalSection( &csThreadLock );

   return dwIdxPos;
}

DWORD VSBDataBase::LoadChunck( 
 DWORD dwIdxPos,
 LPVSBINFO *lplpvsbInfo,  // Ptr of a CV2Sprite Type
 DWORD dwOffLoad,
 DWORD dwMaxLoad,
 LPBYTE lpBuffer
) {
   EnterCriticalSection( &csThreadLock );
	
   if (!IndexInfo || dwIdxPos >= dwNbIndex ||
       dwOffLoad > IndexInfo[dwIdxPos].dwSize ||
       dwMaxLoad > IndexInfo[dwIdxPos].dwSize - dwOffLoad)
   {
      LeaveCriticalSection(&csThreadLock);
      return 0xFFFFFFFF;
   }
   qwOffset = static_cast<QWORD>(IndexInfo[dwIdxPos].dwOffset) + dwOffLoad;
   GetFromBuffer3(lpBuffer, dwMaxLoad);

	LeaveCriticalSection( &csThreadLock );

   return dwIdxPos;
}

      
      

