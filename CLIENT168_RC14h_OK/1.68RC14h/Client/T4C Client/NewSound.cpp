#include "pch.h"
#include <windows.h>
#include "NewSound.h"
#include "Global.h"
#include "Packet.h"
#include "App.h"
#include "SaveGame.h"
extern CSaveGame g_SaveGame;


T3VSBFilter::T3VSBFilter( VOID ) {
	dwIdxPos = 0xFFFFFFFF;
	lpvsbInfo = NULL;
}

T3VSBFilter::~T3VSBFilter( VOID ) {
	Release();
}


LPWAVEFORMATEX T3VSBFilter::GetWaveFormatEx( VOID ) {
    if (vorbis_.Ready()) return vorbis_.GetWaveFormatEx();
	if (lpvsbInfo) {
		return &wfmtx;
	}
	return NULL;
}

DWORD T3VSBFilter::GetSize( VOID ) {
    if (vorbis_.Ready()) return vorbis_.GetSize();
	if (lpvsbInfo) {
		return lpvsbInfo->dwSize;
	}
	return 0;
}

VOID T3VSBFilter::Release(VOID) {
    vorbis_.Release();
    // At global teardown the database may already have been destroyed.
    if (ug_T3SoundManager && dwIdxPos != 0xFFFFFFFF) {
        EnterCriticalSection(&ug_Database2_44444.csThreadLock);
        DatabaseReleaseVSB(dwIdxPos);
        LeaveCriticalSection(&ug_Database2_44444.csThreadLock);
    }
    dwIdxPos = 0xFFFFFFFF;
    lpvsbInfo = NULL;
}

VOID T3VSBFilter::LoadSegment(DWORD start, DWORD end, LPBYTE data) {
    ReadSegment(start, end, data);
}

bool T3VSBFilter::ReadSegment(DWORD start, DWORD end, LPBYTE data) {
    if (vorbis_.Ready()) return vorbis_.ReadSegment(start, end, data);
    if (!lpvsbInfo || dwIdxPos == 0xFFFFFFFF || !data || start > end || end > lpvsbInfo->dwSize)
        return false;
    DatabaseLoadVSBChunck(dwIdxPos, &lpvsbInfo, start, end-start, data);
    return true;
}

VOID T3VSBFilter::Create( LPTSTR lpszUserID, DWORD dwType, bool preferVorbis ) {
	Release();
    if (ug_T3SoundManager && (ug_T3SoundManager->fFlag & TS_SOUNDDRIVER)) {
        if (preferVorbis) {
            auto result = vorbis_.OpenForSoundId(lpszUserID);
            if (result == t5c::audio::VorbisAudioSource::OpenResult::Ready) return;
            if (result == t5c::audio::VorbisAudioSource::OpenResult::Invalid)
                t5c::render::TraceRenderLaunch("audio",
                    ("Ogg override rejected; using VSB: " + t5c::audio::VorbisPath(lpszUserID)).c_str());
        }

	   dwIdxPos = DatabaseLoadVSB(lpszUserID, &lpvsbInfo);
      if (dwIdxPos == 0xFFFFFFFF)
         dwIdxPos = DatabaseLoadVSB("General error sound", &lpvsbInfo);
      if (dwIdxPos == 0xFFFFFFFF || !lpvsbInfo) return;

	   wfmtx.wFormatTag      = WAVE_FORMAT_PCM;
		wfmtx.nChannels       = dwType == TS_STREAMING ? 2 : 1;
	   wfmtx.nSamplesPerSec  = lpvsbInfo->wHertz;
	   wfmtx.nAvgBytesPerSec = (lpvsbInfo->bBits / 8) * lpvsbInfo->wHertz * wfmtx.nChannels;
	   wfmtx.nBlockAlign     = lpvsbInfo->bBits / 8 * wfmtx.nChannels;
	   wfmtx.wBitsPerSample  = lpvsbInfo->bBits;
		wfmtx.cbSize          = 0;
		if (dwType == TS_STREAMING) {
			LOG << "SoundName [" << lpszUserID << "] Info [" << lpvsbInfo->wHertz << ", " << lpvsbInfo->bBits << ", " << wfmtx.nChannels << "]\r\n";
		}
	}
};

T3VSBSound::T3VSBSound( VOID ) { 
   Load = FALSE; 
   dwCount = 0;
   currentlyPlaying = false;
}

T3VSBSound::~T3VSBSound( VOID ) { 
   Release(TRUE);
}


VOID T3VSBSound::Create( LPTSTR lpszFile, DWORD dwType) 
{ 
   /*
   if (Custom.gNoMusic) 
   // Si l'option de pas decompresser la music est TRUE.
      return; 
   */

   dwCount++;

   if (!Load) {
   // Si c pas deja loader, on load.
      strncpy_s(SoundName, sizeof(SoundName), lpszFile, _TRUNCATE);
      
      Load = TRUE; 
      wfFilter.Create( lpszFile, dwType ); 
      sbBuffer.Create( &wfFilter, dwType, 1000 );
      if (!(sbBuffer.dwType & (TS_MEMORY | TS_STREAMING)) && wfFilter.IsVorbis()) {
         t5c::render::TraceRenderLaunch("audio", "Ogg buffer creation failed; retrying VSB");
         wfFilter.Create(lpszFile, dwType, false);
         sbBuffer.Create(&wfFilter, dwType, 1000);
      }
      if (!(sbBuffer.dwType & (TS_MEMORY | TS_STREAMING))) {
         wfFilter.Release(); Load = FALSE; dwCount = 0; return;
      }
      SetVolume(10);
   } 
}

VOID T3VSBSound::Play( BOOL f ) 
{
   /*
   if (Custom.gNoMusic)
   // Si l'option de pas decompresser la music est TRUE.
      return; 
   */

   if (!Load)
   // Si le dessins est pas loader
      return;

 
   if (g_Var.inGame) {
      if (g_SaveGame.GetOptionsParam()->dwSoundVol && sbBuffer.dwType & TS_MEMORY) {
         SetVolume(g_SaveGame.GetOptionsParam()->dwSoundVol);
         sbBuffer.Play((sbBuffer.dwType & TS_STREAMING) ? TRUE : FALSE); 
         currentlyPlaying = sbBuffer.IsPlaying();
      } else if (sbBuffer.dwType & TS_STREAMING) {
         sbBuffer.Play((sbBuffer.dwType & TS_STREAMING) ? TRUE : FALSE);
         currentlyPlaying = sbBuffer.IsPlaying();
      }
   } 
   else if (sbBuffer.dwType & TS_STREAMING) 
   {
      sbBuffer.Play((sbBuffer.dwType & TS_STREAMING) ? TRUE : FALSE);
      currentlyPlaying = sbBuffer.IsPlaying();
   }
   else if(f==2)
   {
      sbBuffer.Play(FALSE);
      currentlyPlaying = sbBuffer.IsPlaying();
   }
}

VOID T3VSBSound::Stop( BOOL f ) 
{
   /*if (Custom.gNoMusic) 
   // Si l'option de pas decompresser la music est TRUE.
      return; 
   */
   
   if (!Load)
   // Si le dessins est pas loader
      return;

      sbBuffer.Stop(); 
      currentlyPlaying = false;
   /*
   }*/ 
}

VOID T3VSBSound::SetVolume( DWORD v ) 
{ 
   /*
   if (Custom.gNoMusic) 
   // Si l'option de pas decompresser la music est TRUE.
      return; 
   */
   
   if (!Load)
   // Si le dessins est pas loader
      return;

   if (v == 0) { 
   // Si le volume est a 0.
      Stop(FALSE); 
   } else { 
      sbBuffer.SetVolume( static_cast<DWORD>(-166 * (10 - static_cast<int>(v > 10 ? 10 : v))) ); 
   } 
}

VOID T3VSBSound::CopyWave(T3VSBSound* vsb) {
    if (!vsb || vsb == this) return;
    Release(TRUE);
    if (sbBuffer.Duplicate(vsb->sbBuffer)) {
        Load = TRUE;
        dwCount = 1;
        sprintf_s(SoundName, "Copy of %.90s", vsb->SoundName);
    }
}

VOID T3VSBSound::Release( BOOL bForce ) 
{
   /*
   if (Custom.gNoMusic) 
   // Si l'option de pas decompresser la music est TRUE.
      return; 
   */
   
   if (!Load) {
      dwCount = 0;
      return;
   }
   
   dwCount--;
  
   if (!dwCount || bForce) {

      if (bForce)
         dwCount = 0;
      sbBuffer.Release(); 
      wfFilter.Release(); 
      Load = FALSE; 
      currentlyPlaying = false;
   }
}

bool T3VSBSound::isPlaying(void) {
   return currentlyPlaying;
}