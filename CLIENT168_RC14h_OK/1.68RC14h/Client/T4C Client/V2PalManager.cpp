#include "pch.h"
#include "V2PalManager.h"
#include <string>
#include "RustZlib.h"
#include "RustResourceIndex.h"
#include <new>
#include "MD5\MD5Checksum.h"

using namespace std;


#define V2DATABASE_PALETTE  "gamefiles\\V2ColorI.dpd" // steph gamefiles au lieu de Game Files

CV2PalManager::CV2PalManager()
{
   m_pV2Palette = NULL;
   m_dwNbrPalette = 0;
   char   strChksumMd5[33];
   char   *pstrMD5Part2 = &strChksumMd5[16];
   ULONG  ulTailleUnpack;
   ULONG  ulTaillePack;
   BYTE   uchChksum;

   FILE *pFilePal = fopen(V2DATABASE_PALETTE,"rb");
   if(!pFilePal)
      return ;
   if (fread(strChksumMd5, 1, 16, pFilePal) != 16 ||
        fread(&ulTailleUnpack, 4, 1, pFilePal) != 1 ||
        fread(&ulTaillePack, 4, 1, pFilePal) != 1 ||
        fread(pstrMD5Part2, 1, 17, pFilePal) != 17 ||
        !ulTailleUnpack || !ulTaillePack ||
        ulTailleUnpack > static_cast<size_t>(-1) / 2 || ulTaillePack > static_cast<size_t>(-1) / 2)
    {
        fclose(pFilePal);
        return;
    }
    strChksumMd5[32] = 0;
    BYTE* pchData = new (std::nothrow) BYTE[ulTailleUnpack];
    BYTE* pCompressed = new (std::nothrow) BYTE[ulTaillePack];
    const bool read = pchData && pCompressed &&
        fread(pCompressed, 1, ulTaillePack, pFilePal) == ulTaillePack &&
        fread(&uchChksum, 1, 1, pFilePal) == 1;
    fclose(pFilePal);
    if (!read)
    {
        delete[] pchData;
        delete[] pCompressed;
        return;
    }

   BYTE uchVal = CalcChecksumComp2(pCompressed,ulTaillePack);
   if(uchVal != uchChksum)
   {
      delete []pchData;
      delete []pCompressed;
      return;
   }


   if(t5c::resource::Inflate<t5c::resource::Kind::Palette>(pchData,&ulTailleUnpack,pCompressed,ulTaillePack) != S_OK)
   {
      delete[] pchData;
      delete[] pCompressed;
      return;
   }

   char *pstrMD5 = CMD5Checksum::GetMD5(pchData,ulTailleUnpack);
   if(strcmp(pstrMD5,strChksumMd5)!= 0)
   {
      delete []pchData;
      delete []pCompressed;
      delete []pstrMD5;
      return;
   }

   static_assert(sizeof(PalInfo) == sizeof(T5cPaletteIndexEntry), "legacy palette record");
   T5cResourceIndex index(t5c_index_parse(pchData, ulTailleUnpack, 1));
   delete[] pchData;
   delete[] pCompressed;
   delete[] pstrMD5;
   if (!index.Valid() || !index.Count())
   {
      t5c::render::TraceRenderLaunch("resource-index", "Rust palette index rejected");
      return;
   }

   m_pV2Palette = new (std::nothrow) PalInfo[index.Count()];
   if (!m_pV2Palette)
      return;
   for (size_t i = 0; i < index.Count(); ++i)
   {
      T5cPaletteIndexEntry entry;
      if (!index.Get(i, entry))
      {
         delete[] m_pV2Palette;
         m_pV2Palette = NULL;
         return;
      }
      memcpy(m_pV2Palette[i].lpszID, entry.name, sizeof(entry.name));
      memcpy(m_pV2Palette[i].lpSpritePal, entry.colors, sizeof(entry.colors));
   }
   m_dwNbrPalette = static_cast<UINT>(index.Count());
   char trace[128] = {};
   _snprintf_s(trace, sizeof(trace), _TRUNCATE, "Rust palette index parsed: %u records, %u skipped",
       m_dwNbrPalette, static_cast<unsigned>(index.Skipped()));
   t5c::render::TraceRenderLaunch("resource-index", trace);

   //m_plRefPal.LoadPalette("Bright1"); // DaP désactivation (semble empêcher le lancement du jeu)
   

}

CV2PalManager::~CV2PalManager()
{
    delete []m_pV2Palette;
}

LPBYTE CV2PalManager::GetPal(const char *lpszID, int PalNb) 
{
	UINT iLen = 0;//NM
	LPBYTE lpbBestPal = m_plRefPal.lpSpritePal;
   //if(m_plRefPal.lpSpritePal != NULL)
   //   return lpbBestPal;

	char Temp[100];
	for (int i = m_dwNbrPalette-1; i >= 0; i--) 
	{
		if (PalNb == 1) 
		{
			if (!strnicmp(m_pV2Palette[i].lpszID, lpszID, strlen(m_pV2Palette[i].lpszID)) && iLen < strlen(m_pV2Palette[i].lpszID))  {
				lpbBestPal = (LPBYTE)(m_pV2Palette[i]).lpSpritePal;
				iLen = strlen(m_pV2Palette[i].lpszID);
			}
		} 
		else 
		{
			if( PalNb < 10 ) 
			{
				if (m_pV2Palette[i].lpszID[strlen(m_pV2Palette[i].lpszID)-1] == PalNb + '0')  
				{
					strcpy(Temp, m_pV2Palette[i].lpszID);
					Temp[strlen(Temp)-1] = 0;
					if (!strnicmp(Temp, lpszID, strlen(Temp)) && iLen < strlen(Temp))  
					{
						LOG << "\r\nSelecting pallet for sprite (pallet under 10) " << m_pV2Palette[i].lpszID;
						LOG << "\r\nSelected best pallet ("<< PalNb << ") : " << (unsigned char)(m_pV2Palette[i]).lpSpritePal;
						lpbBestPal = (LPBYTE)(m_pV2Palette[i]).lpSpritePal;
						iLen = strlen(Temp);
					}
				}
			} 
			else 
			{
				string strTemp(m_pV2Palette[i].lpszID);
				if (strTemp.size() >= 2 && atoi(strTemp.substr(strTemp.size()-2, 2).c_str()) == PalNb)  
				{
					strcpy(Temp, m_pV2Palette[i].lpszID);
					Temp[strlen(Temp)-2] = 0;
					if (!strnicmp(Temp, lpszID, strlen(Temp)) && iLen < strlen(Temp))  
					{
						LOG << "\r\nSelecting pallet for sprite (pallet above 10) " << m_pV2Palette[i].lpszID;
						LOG << "\r\nSelected best pallet ("<< PalNb << ") : " << (unsigned char)(m_pV2Palette[i]).lpSpritePal;
						lpbBestPal = (LPBYTE)(m_pV2Palette[i]).lpSpritePal;
						iLen = strlen(Temp);
					}
				}
			}
		}
	}
	return lpbBestPal;
}

LPBYTE CV2PalManager::GetPalIndex(const char *lpszID, int PalNb) 
{
	//m_plRefPal.LoadPalette("Bright1"); // DaP désactivation (semble empêcher le lancement du jeu)

   LPBYTE pPalTmp = GetPal(lpszID,PalNb);
   LPBYTE lpSpritePal = new BYTE [768];
   memcpy(lpSpritePal,pPalTmp,768);
   return lpSpritePal;
}


CV2PalManager* CV2PalManager::GetInstance(void) 
{
   static CV2PalManager pmInstance;
   return &pmInstance;
}

unsigned char  CV2PalManager::CalcChecksumComp2(unsigned char	*pData, unsigned long dwNbrData)
{
   if(!pData || dwNbrData <=0)
      return 0x00; // pas de données a calculer
   
   unsigned char chkSum;
   unsigned char sumByte = 0x00;
   // on additionne tous les BYTES sauf le checksum...
   for(DWORD i=0;i<dwNbrData-1;i++)
   {
      sumByte += pData[i];
   }

   chkSum = 256 - (sumByte);

   return chkSum;
}