#ifndef __T3SOUND_H
#define __T3SOUND_H
#include <windows.h>
#include <mmsystem.h>
#include <mmreg.h>
#include <vector>
#include <memory>
#include "NewString.h"
#include <process.h>
#include <string>

#define TS_SOUNDDRIVER 0x0001
#define FLAG DWORD

#define TS_MONO      0x0001
#define TS_STEREO    0x0002

#define TS_STREAMING 0x0001
#define TS_MEMORY    0x0002
#define TS_PLAYING   0x0004

class T3Filter {
	public:
        virtual ~T3Filter() {}
		virtual VOID  			  LoadSegment( DWORD, DWORD, LPBYTE ) = 0;
		virtual DWORD			  GetSize( VOID )							  = 0;
		// Success-aware PCM reads. Legacy WAV sources retain their original
        // behavior; codecs can reject a bad frame instead of playing silence.
        virtual bool ReadSegment(DWORD start, DWORD end, LPBYTE out) {
            LoadSegment(start, end, out);
            return true;
        }
        virtual LPWAVEFORMATEX GetWaveFormatEx( VOID )				  = 0;
};

struct SDL_AudioStream;
class T3SoundManager;

// Format-neutral PCM source (T3Filter) is intentionally distinct from the
// SDL playback buffer. An Ogg/Vorbis decoder need only implement T3Filter.
class T3SoundBuffer {
    friend class T3SoundManager;
public:
    DWORD dwType;
    T3SoundBuffer();
    ~T3SoundBuffer();
    VOID Create(T3Filter*, DWORD dwType = TS_MEMORY, DWORD dwBufferTime = 0);
    VOID Play(BOOL);
    VOID Stop();
    VOID LoadNextChunck();
    VOID Release();
    VOID SetVolume(DWORD);
    bool Duplicate(T3SoundBuffer&);
    bool IsPlaying();
private:
    T3SoundBuffer(const T3SoundBuffer&) = delete;
    T3SoundBuffer& operator=(const T3SoundBuffer&) = delete;
    void StopLocked();
    void ReleaseLocked();
    bool FillLocked();
    void TickLocked();
    T3SoundManager* manager_;
    SDL_AudioStream* stream_;
    T3Filter* source_;
    WAVEFORMATEX format_;
    DWORD size_, position_, target_;
    LONG volume_;
    bool loop_, playing_;
    std::shared_ptr<std::vector<BYTE> > pcm_;
    std::vector<BYTE> scratch_;
};

class T3SoundManager {
    friend class T3SoundBuffer;
public:
    CRITICAL_SECTION csInternal;
    T3SoundBuffer* FadeOut;
    int SoundVolume, Modifier, MaxVolume;
    FLAG fFlag;
    HANDLE hEvent;
    T3SoundManager();
    ~T3SoundManager();
    bool Create(HWND, DWORD, WORD, WORD, std::string& errMsg);
    void FadeOutF(T3SoundBuffer*, int);
    void FadeInF(T3SoundBuffer*, int);
    void Tick();
private:
    T3SoundManager(const T3SoundManager&) = delete;
    T3SoundManager& operator=(const T3SoundManager&) = delete;
    static unsigned __stdcall Worker(void*);
    HANDLE thread_;
    std::vector<T3SoundBuffer*> voices_;
    bool effectLogged_, musicLogged_;
};

// Main thread owns SDL subsystem teardown. The manager itself is joined and
// destroyed by the application's existing ordered shutdown worker.
void T5CQuitAudioOnOwner();
struct T5CAudioOwnerLifetime {
    ~T5CAudioOwnerLifetime() { T5CQuitAudioOnOwner(); }
};

class T3WaveFilter : public T3Filter {
	public:	
		String szFileName;
		MMCKINFO child;
		HMMIO hmfr;
		WAVEFORMATEX wfmtx;

	public:
		T3WaveFilter( VOID );
		~T3WaveFilter( VOID );
		VOID LoadSegment( DWORD, DWORD, LPBYTE );
		LPWAVEFORMATEX GetWaveFormatEx( VOID );
		DWORD GetSize( VOID );
		VOID Create( LPTSTR );
		VOID Release( VOID );
};

class T3WaveSound {
	public:
		T3SoundBuffer sbBuffer;
		T3WaveFilter  wfFilter;

	public:
		~T3WaveSound() { Release(); }
		VOID Create( LPTSTR lpszFile, DWORD dwType ) { sbBuffer.Release(); wfFilter.Create( lpszFile ); sbBuffer.Create( &wfFilter, dwType, 1000 ); }
		VOID Play( VOID ) { sbBuffer.Play(TRUE); }
		VOID Stop( VOID ) { sbBuffer.Stop(); }
		VOID Release( VOID ) { sbBuffer.Release(); wfFilter.Release(); }
		VOID SetVolume( DWORD v ) { sbBuffer.SetVolume( v ); }
};

extern T3SoundManager *ug_T3SoundManager;

void PlayCDAudio(int i, BOOL r);
void StopCDAudio(void);
void OpenCDAudio(void);
void CloseCDAudio(void);
BOOL QueryCDAudio(void);

extern DWORD GlobalCDTrack;
extern HWND  GlobalCDHandle;

#endif