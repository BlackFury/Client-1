#ifndef __MEMMAPFILE
#define __MEMMAPFILE

#include "C2.h"
#include "Random.H"
#include <stdio.h>

// The legacy database interface keeps its logical offsets. Rust owns the
// open file and its buffered reads, size validation and XOR decoding.
class MemMapFile
{
private:
    void* m_archive;
    QWORD m_qwFileSize;
    DWORD m_dwRelativeOffset;
    bool m_bXOR;

    MemMapFile(const MemMapFile&) = delete;
    MemMapFile& operator=(const MemMapFile&) = delete;

public:
    MemMapFile(void);
    ~MemMapFile(void);
    bool Create(LPTSTR, bool bXOR = true);
    void Release(void);
    bool Contains(QWORD offset, DWORD size) const;
    bool TryRead(void* ptr, DWORD size, QWORD offset);
    void CpyMemory(void* ptr, DWORD size, QWORD offset);
    // The Rust parser borrows the open VSB reader and returns an owned index.
    void* ReadVsbIndex();
};

#endif
