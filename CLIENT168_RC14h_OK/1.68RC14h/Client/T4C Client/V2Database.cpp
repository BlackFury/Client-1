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
#include "RenderLaunch.h"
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
    if (sprite && m_resourceIndex.Get(ordinal, entry) && entry.file < NB_FILES &&
        entry.offset <= static_cast<unsigned int>(INT_MAX - sizeof(V2SPRITEHEADER)) &&
        m_pDataBuffer[entry.file].TryRead(&sprite->Header, sizeof(V2SPRITEHEADER), entry.offset))
    {
        nativeMetadata.dwFileOffset = entry.offset;
        nativeMetadata.dwDataFileIndex = entry.file;
        sprite->Header.dwCompType ^= 0xAAAA;
        sprite->Header.flag1 ^= 0x1458;
        sprite->Header.dwWidth ^= 0x1234;
        sprite->Header.dwHeight ^= 0x6242;
        sprite->Header.shOffX1 ^= 0x2355;
        sprite->Header.shOffY1 ^= 0xF6C3;
        sprite->Header.shOffX2 ^= 0xAAF3;
        sprite->Header.shOffY2 ^= 0xAAAA;
        sprite->Header.ushTransparency ^= 0x4321;
        sprite->Header.ushTransColor ^= 0x1234;
        sprite->Header.dwDataUnpack ^= 0xDDCCBBAA;
        sprite->Header.dwDataPack ^= 0xAABBCCDD;

        const int dwOffsetData = static_cast<int>(entry.offset + sizeof(V2SPRITEHEADER));
        switch (sprite->Header.dwCompType)
        {
        case COMP_DD:
            loaded = LoadSprite_DD(&sprite, &nativeMetadata, dwOffsetData);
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
	const DWORD packed = sprite.Header.dwDataPack;
	const DWORD capacity = sprite.Header.dwDataUnpack;
	const bool compressed = width > 180 || height > 180;
	const bool expand = iPalIndex != 0 || sprite.Header.ushTransparency == 6;
	sprite.Data.lpbChunck = NULL;
	sprite.Data.lpDDSurface = NULL;

	// Validate the record before copying it into memory. The old database
	// reader expects an in-range offset and a live file handle.
	MemMapFile& file = m_pDataBuffer[ii->dwDataFileIndex];
	const unsigned long long maxSpan = static_cast<size_t>(-1) / 2;
	bool ok = dwDataCompIndex >= 0 && packed && capacity &&
		packed <= maxSpan && capacity <= maxSpan &&
		file.Contains(static_cast<QWORD>(dwDataCompIndex), packed) &&
		(compressed || packed <= capacity) &&
		(!expand || (width && height && stride <= 65535 &&
			static_cast<unsigned long long>(stride) * height <= maxSpan &&
			sprite.Header.ushTransColor <= 255));

	if (ok)
	{
		sprite.Data.lpbChunck = new (std::nothrow) BYTE[capacity]();
		ok = sprite.Data.lpbChunck != NULL;
	}
	if (ok && compressed)
	{
		BYTE* packedData = new (std::nothrow) BYTE[packed]();
		ok = packedData != NULL;
		if (ok)
		{
			ok = file.TryRead(packedData, packed, dwDataCompIndex) &&
				t5c::resource::Inflate<t5c::resource::Kind::Sprite>(sprite.Data.lpbChunck, &sprite.Header.dwDataUnpack,
				packedData, packed) == 0;
			delete[] packedData;
		}
	}
	else if (ok)
	{
		ok = file.TryRead(sprite.Data.lpbChunck, packed, dwDataCompIndex);
		// Only the bytes actually read are initialized.
		sprite.Header.dwDataUnpack = packed;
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
namespace
{
    bool ReadOuterSprite(MemMapFile& file, V2SPRITEINFO& sprite, int offset)
    {
        const DWORD packed = sprite.Header.dwDataPack;
        const DWORD capacity = sprite.Header.dwDataUnpack;
        const bool compressed = sprite.Header.dwWidth > 180 || sprite.Header.dwHeight > 180;
        sprite.Data.lpbChunck = NULL;
        sprite.Data.lpDDSurface = NULL;
        if (offset < 0 || !packed || !capacity ||
            packed > static_cast<size_t>(-1) / 2 || capacity > static_cast<size_t>(-1) / 2 ||
            (!compressed && packed > capacity) || !file.Contains(offset, packed))
            return false;

        BYTE* output = new (std::nothrow) BYTE[capacity]();
        if (!output)
            return false;
        bool ok = false;
        if (compressed)
        {
            BYTE* input = new (std::nothrow) BYTE[packed]();
            ok = input && file.TryRead(input, packed, offset) &&
                t5c::resource::Inflate<t5c::resource::Kind::Sprite>(
                    output, &sprite.Header.dwDataUnpack, input, packed) == 0;
            delete[] input;
        }
        else
        {
            ok = file.TryRead(output, packed, offset);
            sprite.Header.dwDataUnpack = packed;
        }
        if (!ok)
        {
            delete[] output;
            return false;
        }
        sprite.Data.lpbChunck = output;
        return true;
    }
}

bool CV2Database::LoadSprite_ZIP(LPV2SPRITEINFO *lplpSpriteInfo, LPDATAHEADER ii, LPCTSTR lpszID, LPBYTE lpPal, int iPalIndex, int dwDataCompIndex)
{
	V2SPRITEINFO& sprite = **lplpSpriteInfo;
	if (!ReadOuterSprite(m_pDataBuffer[ii->dwDataFileIndex], sprite, dwDataCompIndex))
		return false;

	// now data will be like old format...

	if (iPalIndex != 0 || (*lplpSpriteInfo)->Header.ushTransparency == 6)
	{
        unsigned long dwTailleUnc = 0;
        if (sprite.Header.dwDataUnpack >= 4)
            memcpy(&dwTailleUnc, sprite.Data.lpbChunck, 4);
        BYTE* pchUnpack = dwTailleUnc && dwTailleUnc <= static_cast<size_t>(-1) / 2
            ? new (std::nothrow) BYTE[dwTailleUnc] : NULL;
        const size_t stride = (static_cast<size_t>(sprite.Header.dwWidth) + 3) & ~static_cast<size_t>(3);
        if (!pchUnpack || sprite.Header.dwDataUnpack <= 4 ||
            t5c::resource::Inflate<t5c::resource::Kind::Sprite>(pchUnpack, &dwTailleUnc,
                sprite.Data.lpbChunck + 4, sprite.Header.dwDataUnpack - 4) != 0 ||
            static_cast<unsigned long long>(stride) * sprite.Header.dwHeight > dwTailleUnc)
        {
            delete[] pchUnpack;
            delete[] sprite.Data.lpbChunck;
            sprite.Data.lpbChunck = NULL;
            return false;
        }

		// on dois construire la surface directX et changer le type
		// pour dire que maintenant il est non compresser...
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

	return true;
}

//////////////////////////////////////////////////////////////////////////////////////////
// Load a Sprite RAW.
// 
//////////////////////////////////////////////////////////////////////////////////////////
bool CV2Database::LoadSprite_DD(LPV2SPRITEINFO *lplpSpriteInfo, LPDATAHEADER ii, int dwDataCompIndex)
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



