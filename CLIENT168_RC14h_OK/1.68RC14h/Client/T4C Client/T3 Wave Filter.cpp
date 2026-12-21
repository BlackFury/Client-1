#include "T3Sound.h"

LPWAVEFORMATEX T3WaveFilter::GetWaveFormatEx() {
    return hmfr ? &wfmtx : NULL;
}
DWORD T3WaveFilter::GetSize() { return hmfr ? child.cksize : 0; }
VOID T3WaveFilter::Release() {
    if (hmfr) mmioClose(hmfr, 0);
    hmfr = NULL;
    ZeroMemory(&child, sizeof(child));
    ZeroMemory(&wfmtx, sizeof(wfmtx));
}
T3WaveFilter::T3WaveFilter() : child(), hmfr(NULL), wfmtx() {}
T3WaveFilter::~T3WaveFilter() { Release(); }

VOID T3WaveFilter::LoadSegment(DWORD start, DWORD end, LPBYTE data) {
    if (!hmfr || start > end || end > child.cksize ||
        child.dwDataOffset > 0x7FFFFFFFu - end) return;
    // The positions supplied by playback are PCM-relative, not file-relative.
    if (mmioSeek(hmfr, static_cast<LONG>(child.dwDataOffset + start), SEEK_SET) >= 0)
        mmioRead(hmfr, reinterpret_cast<char*>(data), static_cast<LONG>(end - start));
}

VOID T3WaveFilter::Create(LPTSTR path) {
    Release();
    hmfr = mmioOpen(path, NULL, MMIO_READ | MMIO_ALLOCBUF);
    if (!hmfr) return;
    MMCKINFO parent = {};
    parent.fccType = mmioFOURCC('W','A','V','E');
    child.ckid = mmioFOURCC('f','m','t',' ');
    if (mmioDescend(hmfr, &parent, NULL, MMIO_FINDRIFF) != 0 ||
        mmioDescend(hmfr, &child, &parent, MMIO_FINDCHUNK) != 0 ||
        child.cksize < 16 || mmioRead(hmfr, reinterpret_cast<char*>(&wfmtx), 16) != 16 ||
        mmioAscend(hmfr, &child, 0) != 0) {
        Release();
        return;
    }
    child.ckid = mmioFOURCC('d','a','t','a');
    if (mmioDescend(hmfr, &child, &parent, MMIO_FINDCHUNK) != 0) Release();
}
