#include "pch.h"
#include <windows.h>
#include <stdio.h>
#pragma warning( disable: 4786 )
#include "V2Database.h"
#include "WarningBox.h"
#include "PowerDebug.h"
#include "IDirectXDraw.h"
#include "App.h"
#include "Global.h"
#include "V2PalManager.h"
#include "MemMapFile.h"
#include "TFCPlayer.h"
#include "RustZlib.h"
#include "RustResourceIndex.h"
#include "MD5\MD5Checksum.h"
#include "RustSpriteNck.h"
#include "RustSpriteResource.h"
#include "RenderLaunch.h"
#include "SpriteReferenceDiagnostic.h"
#include "ArmorSignReference.h"
#include "BenchReference.h"
#include <new>
#include <limits.h>

// The decoder and indexed sprite converter share one Rust static library.
extern "C" int __cdecl t5c_indexed_blit_rgb16(
	const unsigned char* pixels, size_t pixelsLen,
	const unsigned char* palette, size_t paletteLen,
	unsigned char* output, size_t outputLen,
	size_t width, size_t height, size_t stride, size_t pitch,
	unsigned int redDown, unsigned int redUp,
	unsigned int greenDown, unsigned int greenUp,
	unsigned int blueDown, unsigned int blueUp);

namespace
{
    // The renderer's historical struct is not the on-disk wire format.
    void SetNativeHeader(V2SPRITEHEADER& dst, const T5cSpriteHeader& h)
    {
        dst.dwCompType = h.kind; dst.flag1 = h.flags;
        dst.dwWidth = h.width; dst.dwHeight = h.height;
        dst.shOffX1 = h.x1; dst.shOffY1 = h.y1;
        dst.shOffX2 = h.x2; dst.shOffY2 = h.y2;
        dst.ushTransparency = h.transparency; dst.ushTransColor = h.transparent_index;
        dst.dwDataUnpack = h.unpacked; dst.dwDataPack = h.packed;
    }

    T5cSpriteHeader NativeMetadata(const V2SPRITEHEADER& h)
    {
        T5cSpriteHeader meta = { h.dwCompType, h.flag1, h.dwWidth, h.dwHeight,
            h.shOffX1, h.shOffY1, h.shOffX2, h.shOffY2, h.ushTransparency,
            h.ushTransColor, h.dwDataUnpack, h.dwDataPack };
        return meta;
    }

    // Shared for DD, NCK and ZIP. Rust reads the raw or zlib-wrapped bytes
    // directly from the archive handle; the native caller owns output storage.
    bool ReadOuterSprite(MemMapFile& file, V2SPRITEINFO& sprite, int offset)
    {
        const T5cSpriteHeader meta = NativeMetadata(sprite.Header);
        sprite.Data.lpbChunck = NULL;
        sprite.Data.lpDDSurface = NULL;
        if (offset < 0 || !meta.packed || !meta.unpacked ||
            meta.packed > static_cast<size_t>(-1) / 2 || meta.unpacked > static_cast<size_t>(-1) / 2 ||
            (meta.width <= 180 && meta.height <= 180 && meta.packed > meta.unpacked) ||
            !file.Contains(offset, meta.packed))
            return false;
        BYTE* output = new (std::nothrow) BYTE[meta.unpacked];
        if (!output)
            return false;
        size_t written = 0;
        if (!file.ReadSpritePayload(offset, meta, output, meta.unpacked, written))
        {
            delete[] output;
            return false;
        }
        sprite.Header.dwDataUnpack = static_cast<DWORD>(written);
        sprite.Data.lpbChunck = output;
        return true;
    }

    void DestroyNativeSprite(LPV2SPRITEINFO sprite)
    {
        if (!sprite) return;
        delete[] sprite->Data.lpbChunck;
        sprite->Data.lpbChunck = NULL;
        if (sprite->Data.lpDDSurface && !g_boQuitApp)
            sprite->Data.lpDDSurface->Release();
        sprite->Data.lpDDSurface = NULL;
        delete sprite;
    }

	// DirectDraw retains ownership of the surface; the Rust call is synchronous.
	void BlitIndexedSprite(LPDIRECTDRAWSURFACE surface, const BYTE* pixels, size_t pixelsLen,
		const BYTE* palette, size_t width, size_t height)
	{
		if (!surface || !pixels || !palette || !width || !height)
		{
			OutputDebugStringA("T5C: invalid indexed sprite.\n");
			return;
		}

		DDSURFACEDESC desc = {};
		desc.dwSize = sizeof(desc);
		if (FAILED(surface->Lock(NULL, &desc, DDLOCK_WAIT | DDLOCK_SURFACEMEMORYPTR, NULL)))
		{
			OutputDebugStringA("T5C: unable to lock indexed sprite surface.\n");
			return;
		}

		bool converted = false;
		const size_t rowBytes = width * 2; // The source dimensions are WORDs.
		if (desc.lpSurface && desc.lPitch > 0 && static_cast<size_t>(desc.lPitch) >= rowBytes &&
			desc.dwWidth >= width && desc.dwHeight >= height)
		{
			const unsigned long long bytes = static_cast<unsigned long long>(height - 1) *
				static_cast<size_t>(desc.lPitch) + rowBytes;
			if (bytes <= static_cast<size_t>(-1))
			{
				converted = t5c_indexed_blit_rgb16(
					pixels, pixelsLen, palette, 256 * 3,
					static_cast<BYTE*>(desc.lpSurface), static_cast<size_t>(bytes),
					width, height, width, static_cast<size_t>(desc.lPitch),
					lpDXDirectDraw->bRDown, lpDXDirectDraw->bRUp,
					lpDXDirectDraw->bGDown, lpDXDirectDraw->bGUp,
					lpDXDirectDraw->bBDown, lpDXDirectDraw->bBUp) != 0;
			}
		}

		const HRESULT unlocked = surface->Unlock(desc.lpSurface);
		if (!converted || FAILED(unlocked))
			OutputDebugStringA("T5C: indexed sprite conversion failed.\n");
	}


}



//////////////////////////////////////////////////////////////////////////////////////////
// steph gamefiles au lieu de Game Files
//////////////////////////////////////////////////////////////////////////////////////////
#define V2DATABASE_INDEX  "gamefiles\\V2DataI.did"
#define V2DATABASE_DATA   "gamefiles\\V2Data" //need to add index and .dda



#define _RGB16BIT555(r,g,b) ((b & 31) + ((g & 31) << 5) + ((r & 31) << 10))
#define _RGB16BIT565(r,g,b) ((b & 31) + ((g & 63) << 5) + ((r & 31) << 11))
#define _RGB32BIT(a,r,g,b) ((b) + ((g) << 8) + ((r) << 16) + ((a) << 24))

// Set the Unique Global
CV2Database g_V2Database;

//////////////////////////////////////////////////////////////////////////////////////////
CV2Database::CV2Database()
{
	m_pDataBuffer = new MemMapFile[NB_FILES];
	for (int i = 0; i < NB_FILES; i++)
	{
		m_bDataBufferLoaded[i] = false;
	}
	m_dwLastFileindexLoaded = -1;

	m_bIndexLoaded = FALSE;

	InitializeCriticalSection(&csThreadLock);
}

// Destructor ////////////////////////////////////////////////////////////////////////////
CV2Database::~CV2Database()
{
    Release();
    DeleteCriticalSection(&csThreadLock);

	for (int i = 0; i < NB_FILES; i++)
	{
		m_pDataBuffer[i].Release();
		m_bDataBufferLoaded[i] = false;
	}
	if (m_pDataBuffer)
		delete[] m_pDataBuffer;
	m_pDataBuffer = NULL;

}

void CV2Database::Release(void)
{
    EnterCriticalSection(&csThreadLock);
    if (m_nativeCache.Valid())
    {
        T5cCacheStats stats = {};
        if (m_nativeCache.Stats(stats))
        {
            char trace[256] = {};
            _snprintf_s(trace, sizeof(trace), _TRUNCATE,
                "Rust sprite cache shutdown: acquired=%llu released=%llu cancelled=%llu published=%llu evicted=%llu live_refs=%llu resident=%llu",
                static_cast<unsigned long long>(stats.acquisitions),
                static_cast<unsigned long long>(stats.releases),
                static_cast<unsigned long long>(stats.cancellations),
                static_cast<unsigned long long>(stats.publications),
                static_cast<unsigned long long>(stats.evictions),
                static_cast<unsigned long long>(stats.references),
                static_cast<unsigned long long>(stats.resident));
            t5c::render::TraceRenderLaunch("resource-cache", trace);
        }
        // AppManagement calls this after its consumers have stopped.
        for (size_t i = 0, count = m_resourceIndex.Count(); i < count; ++i)
            while (void* object = m_nativeCache.Take(i, true))
                DestroyNativeSprite(static_cast<LPV2SPRITEINFO>(object));
        m_nativeCache.Reset();
    }
    m_resourceIndex.Reset();
    LeaveCriticalSection(&csThreadLock);
}

//////////////////////////////////////////////////////////////////////////////////////////
// Release an Object into the Database.
//////////////////////////////////////////////////////////////////////////////////////////
void CV2Database::Release(LPCTSTR lpszID)
{
    EnterCriticalSection(&csThreadLock);
    const size_t ordinal = FindEntry(lpszID);
    if (ordinal != static_cast<size_t>(-1) && m_nativeCache.Release(ordinal))
    {
        // Rust transfers ownership only at zero references, exactly once
        // per native object (including older representations of this ID).
        while (void* object = m_nativeCache.Take(ordinal))
            DestroyNativeSprite(static_cast<LPV2SPRITEINFO>(object));
    }
    LeaveCriticalSection(&csThreadLock);
}

//////////////////////////////////////////////////////////////////////////////////////////
// Load all Index.
// 
//////////////////////////////////////////////////////////////////////////////////////////
void  CV2Database::LoadIndex()
{
    if (m_bIndexLoaded || m_nativeCache.Valid()) return;
	// load temporary index files...
	char   strChksumMd5[33];
	char   *pstrMD5Part2 = &strChksumMd5[16];
	ULONG  ulTailleUnpack;
	ULONG  ulTaillePack;
	BYTE   uchChksum;

	FILE *pFile = fopen(V2DATABASE_INDEX, "rb");
	if (!pFile)
		return;
	if (fread(strChksumMd5, 1, 16, pFile) != 16 ||
        fread(&ulTailleUnpack, 4, 1, pFile) != 1 ||
        fread(&ulTaillePack, 4, 1, pFile) != 1 ||
        fread(pstrMD5Part2, 1, 17, pFile) != 17 ||
        !ulTailleUnpack || !ulTaillePack ||
        ulTailleUnpack > static_cast<size_t>(-1) / 2 || ulTaillePack > static_cast<size_t>(-1) / 2)
    {
        fclose(pFile);
        return;
    }
    strChksumMd5[32] = 0;
    BYTE* pchData = new (std::nothrow) BYTE[ulTailleUnpack];
    BYTE* pCompressed = new (std::nothrow) BYTE[ulTaillePack];
    const bool read = pchData && pCompressed &&
        fread(pCompressed, 1, ulTaillePack, pFile) == ulTaillePack &&
        fread(&uchChksum, 1, 1, pFile) == 1;
    fclose(pFile);
    if (!read)
    {
        delete[] pchData;
        delete[] pCompressed;
        return;
    }

	BYTE uchVal = CalcChecksumComp2(pCompressed, ulTaillePack);
	if (uchVal != uchChksum)
	{
		delete[]pchData;
		delete[]pCompressed;
		return;
	}


	if (t5c::resource::Inflate<t5c::resource::Kind::Index>(pchData, &ulTailleUnpack, pCompressed, ulTaillePack) != S_OK)
	{
		delete[] pchData;
		delete[] pCompressed;
		return;
	}

	char *pstrMD5 = CMD5Checksum::GetMD5(pchData, ulTailleUnpack);
	if (strcmp(pstrMD5, strChksumMd5) != 0)
	{
		delete[]pchData;
		delete[]pCompressed;
		delete[]pstrMD5;
		return;
	}

    // Hash validation is still performed on the original obfuscated bytes.
    // Rust now decodes names, file numbers and offsets without struct casts.
    static_assert(sizeof(sHeaderFile) == 332, "legacy DDA index record size");
    T5cResourceIndex index(t5c_index_parse(pchData, ulTailleUnpack, 0));
    delete[] pchData;
    delete[] pCompressed;
    delete[] pstrMD5;
    if (!index.Valid() || !index.Count())
    {
        t5c::render::TraceRenderLaunch("resource-index", "Rust DDA index rejected");
        return;
    }

    if (!index.PrepareLookup())
    {
        t5c::render::TraceRenderLaunch("resource-index", "Rust DDA lookup unavailable");
        return;
    }

    // Metadata remains in the Rust index; native object addresses and
    // usage counts live in a separate Rust cache with the same ordinals.
    T5cResourceCache cache(index.Count());
    if (!cache.Valid())
    {
        t5c::render::TraceRenderLaunch("resource-cache", "Rust sprite cache allocation failed");
        return;
    }

    char trace[160] = {};
    _snprintf_s(trace, sizeof(trace), _TRUNCATE,
        "Rust DDA index parsed: %u records, %u skipped, %u unique IDs (Rust lookup active)",
        static_cast<unsigned>(index.Count()), static_cast<unsigned>(index.Skipped()),
        static_cast<unsigned>(index.Unique()));
    t5c::render::TraceRenderLaunch("resource-index", trace);
    m_resourceIndex.Swap(index);
    m_nativeCache.Swap(cache);
    _snprintf_s(trace, sizeof(trace), _TRUNCATE, "Rust sprite cache ready: %u slots",
        static_cast<unsigned>(m_resourceIndex.Count()));
    t5c::render::TraceRenderLaunch("resource-cache", trace);


	//load data memory map file...
	char strName[128];

	for (int i = 0; i < NB_FILES; i++) // DaP ajout de int
	{
		sprintf(strName, "%s%02d.dda", V2DATABASE_DATA, i);
		m_bDataBufferLoaded[i] = m_pDataBuffer[i].Create(strName, false);
		if (m_bDataBufferLoaded[i] == false)
		{
			m_dwLastFileindexLoaded = i - 1;
		}
	}
	m_bIndexLoaded = TRUE;
}

unsigned char  CV2Database::CalcChecksumComp2(unsigned char	*pData, unsigned long dwNbrData)
{
	if (!pData || dwNbrData <= 0)
		return 0x00; // pas de données a calculer

	unsigned char chkSum;
	unsigned char sumByte = 0x00;
	// on additionne tous les BYTES sauf le checksum...
	for (DWORD i = 0; i < dwNbrData - 1; i++)
	{
		sumByte += pData[i];
	}

	chkSum = 256 - (sumByte);

	return chkSum;
}

//////////////////////////////////////////////////////////////////////////////////////////
// Load a Sprite Info Object.
// 
//////////////////////////////////////////////////////////////////////////////////////////
bool CV2Database::HasSprite(LPCTSTR lpszID)
{
    if (!lpszID || !*lpszID) return false;
    EnterCriticalSection(&csThreadLock);
    if (!m_bIndexLoaded) LoadIndex();
    const bool found = FindEntry(lpszID) != static_cast<size_t>(-1);
    LeaveCriticalSection(&csThreadLock);
    return found;
}

DWORD CV2Database::LoadSprite(LPCTSTR lpszID, LPV2SPRITEINFO *lplpSpriteInfo, DWORD dwRelativeIndex,
    LPBYTE lpPal, int iPalIndex)
{
    if (!lplpSpriteInfo) return 0;
    EnterCriticalSection(&csThreadLock);
    *lplpSpriteInfo = NULL;
    if (!m_bIndexLoaded) LoadIndex();

    const size_t ordinal = FindEntry(lpszID);
    char armorActual[65]={};
    if(t5c::armor_reference::Enabled() && t5c::armor_reference::Index(lpszID)>=0 &&
        ordinal!=static_cast<size_t>(-1)) {
        T5cSpriteIndexEntry armorEntry={};
        if(m_resourceIndex.Get(ordinal,armorEntry)) memcpy(armorActual,armorEntry.name,sizeof(armorEntry.name));
    }
    t5c::armor_reference::ResolutionScope armorResolution(lpszID,armorActual[0]?armorActual:nullptr);
    char benchActual[65]={};unsigned benchFile=0,benchOffset=0;
    if(t5c::bench_reference::Enabled() && t5c::bench_reference::Target(lpszID) &&
        ordinal!=static_cast<size_t>(-1)) {
        T5cSpriteIndexEntry e={};if(m_resourceIndex.Get(ordinal,e)) {
            memcpy(benchActual,e.name,sizeof(e.name));benchFile=e.file;benchOffset=e.offset;
        }
    }
    t5c::bench_reference::ResolutionScope benchResolution(lpszID,benchActual[0]?benchActual:nullptr,benchFile,benchOffset);
    void* current = NULL;
    if (ordinal == static_cast<size_t>(-1) || !m_nativeCache.Acquire(ordinal, current))
    {
        LeaveCriticalSection(&csThreadLock);
        return 0;
    }
    LPV2SPRITEINFO cached = static_cast<LPV2SPRITEINFO>(current);
    // Keep the historical representation selection, including palette
    // variants. Rust retains any replaced object until all ID users release.
    if ((iPalIndex == 0 && cached && cached->Data.lpbChunck) || (iPalIndex == 1 && cached))
    {
        *lplpSpriteInfo = cached;
        LeaveCriticalSection(&csThreadLock);
        return 1;
    }

    T5cSpriteIndexEntry entry;
    LPV2SPRITEINFO sprite = new (std::nothrow) V2SPRITEINFO();
    DATAHEADER nativeMetadata = {};
    bool loaded = false;
    BYTE wire[28];
    T5cSpriteHeader decoded = {};
    if (sprite && m_resourceIndex.Get(ordinal, entry) && entry.file < NB_FILES &&
        entry.offset <= static_cast<unsigned int>(INT_MAX - sizeof(wire)) &&
        m_pDataBuffer[entry.file].TryRead(wire, sizeof(wire), entry.offset) &&
        t5c_sprite_decode_header(wire, sizeof(wire), &decoded))
    {
        nativeMetadata.dwFileOffset = entry.offset;
        nativeMetadata.dwDataFileIndex = entry.file;
        SetNativeHeader(sprite->Header, decoded);
        if(t5c::bench_reference::WantsSource(lpszID) && decoded.packed && decoded.packed<=1024*1024) {
            std::vector<BYTE> record(decoded.packed);
            if(m_pDataBuffer[entry.file].TryRead(record.data(),record.size(),entry.offset+sizeof(wire)))
                t5c::bench_reference::Record(wire,sizeof(wire),record.data(),record.size());
        }
        static volatile LONG traced = 0;
        if (InterlockedCompareExchange(&traced, 1, 0) == 0)
            t5c::render::TraceRenderLaunch("sprite", "Rust DDA sprite header decoder active");
        const int dwOffsetData = static_cast<int>(entry.offset + sizeof(wire));
        switch (sprite->Header.dwCompType)
        {
        case COMP_DD:
            loaded = LoadSprite_DD(&sprite, &nativeMetadata, lpszID, dwOffsetData);
            break;
        case COMP_NCK:
            loaded = LoadSprite_NCK(&sprite, &nativeMetadata, lpszID, lpPal, iPalIndex, dwOffsetData);
            break;
        case COMP_ZIP:
            loaded = LoadSprite_ZIP(&sprite, &nativeMetadata, lpszID, lpPal, iPalIndex, dwOffsetData);
            break;
        case COMP_NULL:
            loaded = true;
            break;
        default:
            break;
        }
    }

    if (!loaded || !m_nativeCache.Publish(ordinal, sprite))
    {
        // A failed decode/publication never replaces a live cache entry.
        DestroyNativeSprite(sprite);
        m_nativeCache.Cancel(ordinal);
        LeaveCriticalSection(&csThreadLock);
        return 0;
    }
    *lplpSpriteInfo = sprite;
    LeaveCriticalSection(&csThreadLock);
    return 1;
}

//////////////////////////////////////////////////////////////////////////////////////////
// Load a Sprite No Color Keying.
//////////////////////////////////////////////////////////////////////////////////////////
bool CV2Database::LoadSprite_NCK(LPV2SPRITEINFO *lplpSpriteInfo, LPDATAHEADER ii, LPCTSTR lpszID, LPBYTE lpPal, int iPalIndex, int dwDataCompIndex)
{
	V2SPRITEINFO& sprite = **lplpSpriteInfo;
	const size_t width = sprite.Header.dwWidth;
	const size_t height = sprite.Header.dwHeight;
	const size_t stride = (width + 3) & ~static_cast<size_t>(3);
    const bool expand = iPalIndex != 0 || sprite.Header.ushTransparency == 6;
    sprite.Data.lpbChunck = NULL;
    sprite.Data.lpDDSurface = NULL;
    const unsigned long long maxSpan = static_cast<size_t>(-1) / 2;
    bool ok = (!expand || (width && height && stride <= 65535 &&
            static_cast<unsigned long long>(stride) * height <= maxSpan &&
            sprite.Header.ushTransColor <= 255)) &&
        ReadOuterSprite(m_pDataBuffer[ii->dwDataFileIndex], sprite, dwDataCompIndex);

    if (ok && ((t5c::sprite_reference::Enabled() && strcmp(lpszID,"RockDoor1")==0) || t5c::armor_reference::WantsSource(lpszID) || t5c::bench_reference::WantsSource(lpszID))) {
        const BYTE* actualPal=lpPal?lpPal:CV2PalManager::GetInstance()->GetPal(lpszID,1);
        t5c::sprite_reference::Source(lpszID,sprite,sprite.Data.lpbChunck,sprite.Header.dwDataUnpack,actualPal,COMP_NCK,0);
        t5c::armor_reference::Source(lpszID,sprite,sprite.Data.lpbChunck,sprite.Header.dwDataUnpack,actualPal,COMP_NCK,0);
        t5c::bench_reference::Source(lpszID,sprite,sprite.Data.lpbChunck,sprite.Header.dwDataUnpack,actualPal,COMP_NCK,0);
    }
	if (ok && expand)
	{
		const size_t decodedSize = stride * height;
		BYTE* pixels = new (std::nothrow) BYTE[decodedSize];
		ok = pixels && t5c_nck_unpack_indexed(sprite.Data.lpbChunck,
			sprite.Header.dwDataUnpack, pixels, decodedSize,
			width, height, static_cast<BYTE>(sprite.Header.ushTransColor)) != 0;
		if (ok)
		{
			static volatile LONG traced = 0;
			if (InterlockedCompareExchange(&traced, 1, 0) == 0)
				t5c::render::TraceRenderLaunch("sprite", "Rust NCK indexed decoder active");
			LoadSpriteUnpack_DD(lplpSpriteInfo, ii, pixels, decodedSize, lpszID, lpPal);
			sprite.Header.dwCompType = COMP_DD;
		}
		delete[] pixels;
		delete[] sprite.Data.lpbChunck;
		sprite.Data.lpbChunck = NULL;
	}

	if (!ok)
	{
		delete[] sprite.Data.lpbChunck;
		sprite.Data.lpbChunck = NULL;
		char message[256] = {};
		_snprintf_s(message, sizeof(message), _TRUNCATE, "NCK sprite decode failed: %s", lpszID);
		t5c::render::TraceRenderLaunch("sprite", message);
		return false;
	}

	return true;
}

//////////////////////////////////////////////////////////////////////////////////////////
// Load a Sprite No Color Keying.
// 
// LPV2SPRITEINFO *lplpSpriteInfo,  // Ptr of a Sprite Info.
// LPINDEXINFO ii,         // Position de l'Object dans l'Index.
// LPCTSTR    lpszID,
// LPBYTE     lpPal,
// int        iPalIndex
//////////////////////////////////////////////////////////////////////////////////////////
bool CV2Database::LoadSprite_ZIP(LPV2SPRITEINFO *lplpSpriteInfo, LPDATAHEADER ii, LPCTSTR lpszID, LPBYTE lpPal, int iPalIndex, int dwDataCompIndex)
{
	V2SPRITEINFO& sprite = **lplpSpriteInfo;
	if (!ReadOuterSprite(m_pDataBuffer[ii->dwDataFileIndex], sprite, dwDataCompIndex))
		return false;

	// now data will be like old format...

	if (iPalIndex != 0 || (*lplpSpriteInfo)->Header.ushTransparency == 6)
	{
        const size_t capacity = t5c_sprite_zip_capacity(sprite.Data.lpbChunck, sprite.Header.dwDataUnpack);
        const size_t stride = (static_cast<size_t>(sprite.Header.dwWidth) + 3) & ~static_cast<size_t>(3);
        BYTE* pchUnpack = capacity && sprite.Header.dwWidth && sprite.Header.dwHeight &&
            stride <= 65535 && sprite.Header.ushTransColor <= 255 &&
            static_cast<unsigned long long>(stride) * sprite.Header.dwHeight <= capacity
            ? new (std::nothrow) BYTE[capacity] : NULL;
        size_t dwTailleUnc = 0;
        if (!pchUnpack || !t5c_sprite_unpack_zip(sprite.Data.lpbChunck, sprite.Header.dwDataUnpack,
                pchUnpack, capacity, sprite.Header.dwWidth, sprite.Header.dwHeight, &dwTailleUnc))
        {
            delete[] pchUnpack;
            delete[] sprite.Data.lpbChunck;
            sprite.Data.lpbChunck = NULL;
            return false;
        }
        static volatile LONG traced = 0;
        if (InterlockedCompareExchange(&traced, 1, 0) == 0)
            t5c::render::TraceRenderLaunch("sprite", "Rust ZIP indexed decoder active");

		// on dois construire la surface directX et changer le type
		// pour dire que maintenant il est non compresser...
        if((t5c::sprite_reference::Enabled() && strcmp(lpszID,"RockDoor1")==0) || t5c::armor_reference::WantsSource(lpszID) || t5c::bench_reference::WantsSource(lpszID)) {
            const BYTE* actualPal=lpPal?lpPal:CV2PalManager::GetInstance()->GetPal(lpszID,1);
            t5c::sprite_reference::Source(lpszID,sprite,pchUnpack,dwTailleUnc,actualPal,COMP_ZIP,static_cast<unsigned>(stride));
            t5c::armor_reference::Source(lpszID,sprite,pchUnpack,dwTailleUnc,actualPal,COMP_ZIP,static_cast<unsigned>(stride));
            t5c::bench_reference::Source(lpszID,sprite,pchUnpack,dwTailleUnc,actualPal,COMP_ZIP,static_cast<unsigned>(stride));
        }
		LoadSpriteUnpack_DD(lplpSpriteInfo, ii, pchUnpack, dwTailleUnc, lpszID, lpPal);

		if (pchUnpack)
			delete[]pchUnpack;
		pchUnpack = NULL;

		(*lplpSpriteInfo)->Header.dwCompType = COMP_DD;

		if ((*lplpSpriteInfo)->Data.lpbChunck)
		{
			delete[](*lplpSpriteInfo)->Data.lpbChunck;
			(*lplpSpriteInfo)->Data.lpbChunck = NULL;
		}
	}
    else if(t5c::armor_reference::WantsSource(lpszID) || t5c::bench_reference::WantsSource(lpszID)) {
        const size_t stride=(static_cast<size_t>(sprite.Header.dwWidth)+3)&~static_cast<size_t>(3);
        const size_t capacity=t5c_sprite_zip_capacity(sprite.Data.lpbChunck,sprite.Header.dwDataUnpack);
        BYTE* pixels=(capacity && capacity<=1024*1024 && stride<=512)?new(std::nothrow) BYTE[capacity]:nullptr;
        size_t written=0;
        const bool ok=pixels && t5c_sprite_unpack_zip(sprite.Data.lpbChunck,sprite.Header.dwDataUnpack,pixels,capacity,
            sprite.Header.dwWidth,sprite.Header.dwHeight,&written);
        const BYTE* pal=lpPal?lpPal:CV2PalManager::GetInstance()->GetPal(lpszID,1);
        t5c::armor_reference::Source(lpszID,sprite,ok?pixels:nullptr,ok?written:0,pal,COMP_ZIP,static_cast<unsigned>(stride));
        t5c::bench_reference::Source(lpszID,sprite,ok?pixels:nullptr,ok?written:0,pal,COMP_ZIP,static_cast<unsigned>(stride));
        delete[] pixels;
    }

	return true;
}

//////////////////////////////////////////////////////////////////////////////////////////
// Load a Sprite RAW.
// 
//////////////////////////////////////////////////////////////////////////////////////////
bool CV2Database::LoadSprite_DD(LPV2SPRITEINFO *lplpSpriteInfo, LPDATAHEADER ii, LPCTSTR lpszID, int dwDataCompIndex)
{
	V2SPRITEINFO& sprite = **lplpSpriteInfo;
	if (!ReadOuterSprite(m_pDataBuffer[ii->dwDataFileIndex], sprite, dwDataCompIndex))
		return false;
	if (static_cast<unsigned long long>(sprite.Header.dwWidth) * sprite.Header.dwHeight > sprite.Header.dwDataUnpack)
	{
		delete[] sprite.Data.lpbChunck;
		sprite.Data.lpbChunck = NULL;
		return false;
	}

	WORD wWidth = (*lplpSpriteInfo)->Header.dwWidth;
	WORD wHeight = (*lplpSpriteInfo)->Header.dwHeight;


	{
		DDSURFACEDESC Surface;
		ZeroMemory(&Surface, sizeof(Surface));
		Surface.dwSize = sizeof(Surface);
		Surface.dwFlags = DDSD_CAPS | DDSD_HEIGHT | DDSD_WIDTH;
		Surface.ddsCaps.dwCaps = DDSCAPS_SYSTEMMEMORY;
		Surface.dwWidth = wWidth;
		Surface.dwHeight = wHeight;
		//		LOG << "NAME : " << IndexInfo[dwIdxPos].lpszID << ", " << wWidth << ", " << wHeight << "\r\n";
		DXDErrorHandle(lpDXDirectDraw->CreateGameSurface(&Surface, &(*lplpSpriteInfo)->Data.lpDDSurface, NULL), "Cheap Ass");

		DDCOLORKEY ddColorKey;
		memset(&ddColorKey, (*lplpSpriteInfo)->Header.ushTransColor, sizeof(DDCOLORKEY));
		(*lplpSpriteInfo)->Data.lpDDSurface->SetColorKey(DDCKEY_SRCBLT, &ddColorKey);
	}

	if (CV2PalManager::GetInstance()->m_plRefPal.GetPalette() == nullptr)
		CV2PalManager::GetInstance()->m_plRefPal.LoadPalette("Bright1");
	LPBYTE lpPal = CV2PalManager::GetInstance()->GetPal("", 1);
    if(t5c::sprite_reference::Enabled())
        t5c::sprite_reference::Source(lpszID,sprite,sprite.Data.lpbChunck,sprite.Header.dwDataUnpack,lpPal,COMP_DD,wWidth);
    if(t5c::armor_reference::WantsSource(lpszID))
        t5c::armor_reference::Source(lpszID,sprite,sprite.Data.lpbChunck,sprite.Header.dwDataUnpack,lpPal,COMP_DD,wWidth);
    if(t5c::bench_reference::WantsSource(lpszID))
        t5c::bench_reference::Source(lpszID,sprite,sprite.Data.lpbChunck,sprite.Header.dwDataUnpack,lpPal,COMP_DD,wWidth);
	BlitIndexedSprite((*lplpSpriteInfo)->Data.lpDDSurface,
		(*lplpSpriteInfo)->Data.lpbChunck, (*lplpSpriteInfo)->Header.dwDataUnpack,
		lpPal, wWidth, wHeight);


	if ((*lplpSpriteInfo)->Data.lpbChunck)
		delete[](*lplpSpriteInfo)->Data.lpbChunck;
	(*lplpSpriteInfo)->Data.lpbChunck = NULL;

	return true;
}

//////////////////////////////////////////////////////////////////////////////////////////
// Load a Sprite RAW.
// 
//////////////////////////////////////////////////////////////////////////////////////////
void CV2Database::LoadSpriteUnpack_DD(LPV2SPRITEINFO *lplpSpriteInfo, LPDATAHEADER ii, BYTE *pchUnpackData, size_t unpackedSize, LPCTSTR lpszID, LPBYTE lpPal)
{
	WORD wWidth = (*lplpSpriteInfo)->Header.dwWidth;
	wWidth = (wWidth + 3)&~3;
	WORD wHeight = (*lplpSpriteInfo)->Header.dwHeight;

	DDSURFACEDESC Surface;
	ZeroMemory(&Surface, sizeof(Surface));
	Surface.dwSize = sizeof(Surface);
	Surface.dwFlags = DDSD_CAPS | DDSD_HEIGHT | DDSD_WIDTH;
	Surface.ddsCaps.dwCaps = DDSCAPS_SYSTEMMEMORY;
	Surface.dwWidth = wWidth;
	Surface.dwHeight = wHeight;
	DXDErrorHandle(lpDXDirectDraw->CreateGameSurface(&Surface, &(*lplpSpriteInfo)->Data.lpDDSurface, NULL), "Cheap Ass");

	WORD wPal, wRed, wGreen, wBlue;
//////////////////////////////////////////////////////////////////////////////////////////
// DaP ajout
//////////////////////////////////////////////////////////////////////////////////////////
	if (lpPal == nullptr)
	{
		if(CV2PalManager::GetInstance()->m_plRefPal.GetPalette() == nullptr)
			CV2PalManager::GetInstance()->m_plRefPal.LoadPalette("Bright1");
		lpPal = CV2PalManager::GetInstance()->GetPal(lpszID, 1);
	}
	
	
	
	
	
	
	
	
	
	//LPBYTE lpPal = CV2PalManager::GetInstance()->GetPal(lpszID, 1);

	wPal = (*lplpSpriteInfo)->Header.ushTransColor * 3;

	wRed = (lpPal[wPal]) >> lpDXDirectDraw->bRDown;
	wGreen = (lpPal[wPal + 1]) >> lpDXDirectDraw->bGDown;
	wBlue = (lpPal[wPal + 2]) >> lpDXDirectDraw->bBDown;


	DDCOLORKEY ColorKey;
	ColorKey.dwColorSpaceLowValue = _RGB16BIT565(wRed, wGreen, wBlue);
	ColorKey.dwColorSpaceHighValue = _RGB16BIT565(wRed, wGreen, wBlue);
	(*lplpSpriteInfo)->Data.lpDDSurface->SetColorKey(DDCKEY_SRCBLT, &ColorKey);


	BlitIndexedSprite((*lplpSpriteInfo)->Data.lpDDSurface,
		pchUnpackData, unpackedSize, lpPal, wWidth, wHeight);
}

size_t CV2Database::FindEntry(LPCTSTR lpszID) const
{
    return m_nativeCache.Valid() ? m_resourceIndex.Find(lpszID) : static_cast<size_t>(-1);
}

void CV2Database::GetOffsetAndDB(LPSTR lpszID, long &dwOffset, char &bDB)
{
    EnterCriticalSection(&csThreadLock);
    if (!m_bIndexLoaded) LoadIndex();
    T5cSpriteIndexEntry entry;
    const bool found = m_resourceIndex.Get(FindEntry(lpszID), entry);
    dwOffset = found ? entry.offset : 0;
    bDB = found ? static_cast<char>(entry.file) : 0;
    LeaveCriticalSection(&csThreadLock);
}




#if 0



DWORD Sum(DWORD *V, int Nb)
{
	DWORD T = 0;
	for (int i = 0; i < Nb + 1; i++)
	{
		T += V[i];
	}
	return T;
}





void Database::GetOffsetAndDBPAL(LPSTR lpszID, long &dwOffset, char &bDB)
{
	if (!boIndexLoad)
		LoadIndex();

	IdMap::iterator i = palInfo.find(lpszID);
	if (i == palInfo.end())
	{
		dwOffset = 0;
		bDB = 0;
		LOG << "* ERR = Cannot find Palette ID " << lpszID << ", NbIndex [" << dwNbIndex << "] \r\n";
		return;
	}

	dwOffset = (*i).second->dwOffset;
	bDB = (*i).second->bVSFnb;
}

bool Database::GetNextPalName(LPSTR lpszID)
{
	if (!boIndexLoad)
		LoadIndex();

	static IdMap::iterator i = palInfo.begin();

	if (i == palInfo.end())
	{
		return false;
	}

	// Remove the palette from the global map.
	strcpy(lpszID, (*i).second->lpszID);
	i++;
	return true;
}










//////////////////////////////////////////////////////////////////////////////////////////


#endif



