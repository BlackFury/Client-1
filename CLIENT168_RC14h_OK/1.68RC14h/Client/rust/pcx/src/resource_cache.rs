//! Native resource cache ownership, independent of the legacy C++ object
//! layouts. Rust stores opaque addresses only; only C++ may dereference or
//! destroy them. A caller holds the database lock for acquire/load/publish
//! or release/take transactions. The internal mutex also serializes FFI calls.
use std::ffi::c_void;
use std::ptr;
use std::sync::Mutex;

#[repr(C)]
#[derive(Clone, Copy, Default, Debug, PartialEq, Eq)]
pub struct CacheStats {
    acquisitions: u64,
    cancellations: u64,
    releases: u64,
    publications: u64,
    evictions: u64,
    references: u64,
    resident: u64,
}

#[derive(Default)]
struct Slot {
    refs: u32,
    current: usize,
    // Loading a different representation can replace the current object.
    // Existing legacy users release by resource ID, not by address. Keep
    // old objects alive until all references to that ID have been released.
    retired: Vec<usize>,
}

struct Cache {
    slots: Vec<Slot>,
    stats: CacheStats,
}

impl Cache {
    fn new(count: usize) -> Option<Self> {
        if count == 0 { return None; }
        let mut slots = Vec::new();
        slots.try_reserve_exact(count).ok()?;
        slots.resize_with(count, Slot::default);
        Some(Self { slots, stats: CacheStats::default() })
    }

    fn acquire(&mut self, ordinal: usize) -> Option<usize> {
        let slot = self.slots.get_mut(ordinal)?;
        slot.refs = slot.refs.checked_add(1)?;
        self.stats.acquisitions = self.stats.acquisitions.saturating_add(1);
        self.stats.references += 1;
        Some(slot.current)
    }

    fn publish(&mut self, ordinal: usize, object: usize) -> bool {
        let Some(slot) = self.slots.get_mut(ordinal) else { return false; };
        if object == 0 || slot.refs == 0 { return false; }
        if slot.current == object { return true; }
        // Never allow duplicate ownership of a retired address in this slot.
        if slot.retired.contains(&object) { return false; }
        if slot.current != 0 {
            if slot.retired.try_reserve(1).is_err() { return false; }
            slot.retired.push(slot.current);
        }
        slot.current = object;
        self.stats.publications = self.stats.publications.saturating_add(1);
        self.stats.resident += 1;
        true
    }

    // True means that the caller may drain this ordinal. Never underflow
    // on an extra Release, and do not evict on cancellation of a failed load.
    fn release(&mut self, ordinal: usize, cancel: bool) -> Option<bool> {
        let slot = self.slots.get_mut(ordinal)?;
        if slot.refs > 0 {
            slot.refs -= 1;
            self.stats.references -= 1;
            if cancel {
                self.stats.cancellations = self.stats.cancellations.saturating_add(1);
            } else {
                self.stats.releases = self.stats.releases.saturating_add(1);
            }
        }
        Some(slot.refs == 0)
    }

    // Transfer one address to C++ exactly once. Force is reserved for
    // ordered shutdown, after all game/renderer/audio consumers are stopped.
    fn take(&mut self, ordinal: usize, force: bool) -> usize {
        let Some(slot) = self.slots.get_mut(ordinal) else { return 0; };
        if slot.refs != 0 {
            if !force { return 0; }
            self.stats.references -= u64::from(slot.refs);
            slot.refs = 0;
        }
        let object = if slot.current != 0 {
            std::mem::take(&mut slot.current)
        } else {
            slot.retired.pop().unwrap_or(0)
        };
        if object != 0 {
            self.stats.resident -= 1;
            self.stats.evictions = self.stats.evictions.saturating_add(1);
        }
        object
    }
}

type Handle = Mutex<Cache>;

unsafe fn with_cache<T>(handle: *const c_void, f: impl FnOnce(&mut Cache) -> T) -> Option<T> {
    if handle.is_null() { return None; }
    let handle = unsafe { &*handle.cast::<Handle>() };
    let mut cache = handle.lock().ok()?;
    Some(f(&mut cache))
}

#[no_mangle]
pub extern "C" fn t5c_cache_create(count: usize) -> *mut c_void {
    match Cache::new(count) {
        Some(cache) => Box::into_raw(Box::new(Mutex::new(cache))).cast(),
        None => ptr::null_mut(),
    }
}

#[no_mangle]
pub unsafe extern "C" fn t5c_cache_acquire(handle: *const c_void, ordinal: usize, out: *mut *mut c_void) -> i32 {
    if out.is_null() || (out as usize) % std::mem::align_of::<*mut c_void>() != 0 { return 0; }
    unsafe { out.write(ptr::null_mut()) };
    let result = unsafe { with_cache(handle, |cache| cache.acquire(ordinal)) }.flatten();
    match result {
        Some(object) => { unsafe { out.write(object as *mut c_void) }; 1 }
        None => 0,
    }
}

#[no_mangle]
pub unsafe extern "C" fn t5c_cache_publish(handle: *const c_void, ordinal: usize, object: *mut c_void) -> i32 {
    unsafe { with_cache(handle, |cache| cache.publish(ordinal, object as usize)) }.unwrap_or(false) as i32
}

#[no_mangle]
pub unsafe extern "C" fn t5c_cache_cancel(handle: *const c_void, ordinal: usize) {
    let _ = unsafe { with_cache(handle, |cache| cache.release(ordinal, true)) };
}

#[no_mangle]
pub unsafe extern "C" fn t5c_cache_release(handle: *const c_void, ordinal: usize) -> i32 {
    unsafe { with_cache(handle, |cache| cache.release(ordinal, false)) }.flatten().unwrap_or(false) as i32
}

#[no_mangle]
pub unsafe extern "C" fn t5c_cache_take(handle: *const c_void, ordinal: usize, force: i32) -> *mut c_void {
    unsafe { with_cache(handle, |cache| cache.take(ordinal, force != 0)) }.unwrap_or(0) as *mut c_void
}

#[no_mangle]
pub unsafe extern "C" fn t5c_cache_stats(handle: *const c_void, out: *mut CacheStats) -> i32 {
    // Win32 C++ stack objects can be only four-byte aligned, despite the
    // eight-byte fields in this C wire struct. Do not form an aligned reference.
    if out.is_null() { return 0; }
    let Some(stats) = (unsafe { with_cache(handle, |cache| cache.stats) }) else { return 0; };
    unsafe { out.write_unaligned(stats) };
    1
}

#[no_mangle]
pub unsafe extern "C" fn t5c_cache_free(handle: *mut c_void) {
    if !handle.is_null() {
        // C++ must have drained the native objects first. Rust never frees a
        // foreign address, including on failure or process shutdown.
        unsafe { drop(Box::from_raw(handle.cast::<Handle>())) };
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn stats_accepts_win32_four_byte_alignment() {
        #[repr(align(8))]
        struct Storage([u8; 64]);
        let mut storage = Storage([0xa6; 64]);
        let handle = t5c_cache_create(1);
        assert!(!handle.is_null());
        let mut object = ptr::null_mut();
        unsafe {
            assert_eq!(t5c_cache_acquire(handle, 0, &mut object), 1);
            let out = storage.0.as_mut_ptr().add(4).cast::<CacheStats>();
            assert_eq!(t5c_cache_stats(handle, out), 1);
            let stats = out.read_unaligned();
            assert_eq!(stats.acquisitions, 1);
            assert_eq!(stats.references, 1);
            assert_eq!(&storage.0[..4], &[0xa6; 4]);
            assert_eq!(&storage.0[60..], &[0xa6; 4]);
            t5c_cache_free(handle);
        }
    }

    #[test]
    fn shared_object_lives_until_last_reference() {
        let mut c = Cache::new(2).unwrap();
        assert_eq!(c.acquire(0), Some(0));
        assert!(c.publish(0, 100));
        assert_eq!(c.acquire(0), Some(100));
        assert_eq!(c.release(0, false), Some(false));
        assert_eq!(c.take(0, false), 0);
        assert_eq!(c.release(0, false), Some(true));
        assert_eq!(c.take(0, false), 100);
        assert_eq!(c.take(0, false), 0);
        assert_eq!(c.release(0, false), Some(true));
        assert_eq!(c.stats.references, 0);
        assert_eq!(c.stats.resident, 0);
        assert_eq!(c.stats.releases, 2);
    }

    #[test]
    fn variants_are_not_evicted_while_other_users_exist() {
        let mut c = Cache::new(1).unwrap();
        assert_eq!(c.acquire(0), Some(0));
        assert!(c.publish(0, 100));
        assert_eq!(c.acquire(0), Some(100));
        assert!(c.publish(0, 200));
        assert!(c.publish(0, 200)); // no duplicate entry
        assert!(!c.publish(0, 100)); // a retired pointer cannot be published twice
        assert_eq!(c.acquire(0), Some(200));
        assert!(c.publish(0, 300));
        assert_eq!(c.stats.resident, 3);
        assert_eq!(c.release(0, false), Some(false));
        assert_eq!(c.release(0, false), Some(false));
        assert_eq!(c.take(0, false), 0);
        assert_eq!(c.release(0, false), Some(true));
        assert_eq!([c.take(0, false), c.take(0, false), c.take(0, false), c.take(0, false)], [300, 200, 100, 0]);
        assert_eq!(c.stats.publications, 3);
        assert_eq!(c.stats.evictions, 3);
        assert_eq!(c.stats.resident, 0);
    }

    #[test]
    fn failed_load_cancel_and_invalid_slots_do_not_change_live_object() {
        assert!(Cache::new(0).is_none());
        let mut c = Cache::new(2).unwrap();
        assert!(!c.publish(0, 100)); // no acquisition
        assert_eq!(c.acquire(2), None);
        assert_eq!(c.release(2, false), None);
        assert_eq!(c.take(2, true), 0);
        assert_eq!(c.acquire(0), Some(0));
        assert!(c.publish(0, 100));
        assert_eq!(c.acquire(0), Some(100));
        assert!(!c.publish(0, 0));
        assert_eq!(c.release(0, true), Some(false));
        assert_eq!(c.take(0, false), 0);
        assert_eq!(c.stats.cancellations, 1);
        assert_eq!(c.stats.references, 1);
        assert_eq!(c.release(0, false), Some(true));
        assert_eq!(c.take(0, false), 100);
        // Counter overflow must reject the acquire, not wrap to zero.
        c.slots[1].refs = u32::MAX;
        assert_eq!(c.acquire(1), None);
        assert_eq!(c.slots[1].refs, u32::MAX);
    }

    #[test]
    fn forced_shutdown_drains_all_objects_once() {
        let mut c = Cache::new(2).unwrap();
        c.acquire(0).unwrap();
        assert!(c.publish(0, 100));
        c.acquire(0).unwrap();
        assert!(c.publish(0, 200));
        c.acquire(1).unwrap();
        assert!(c.publish(1, 300));
        assert_eq!(c.take(0, false), 0);
        assert_eq!(c.take(0, true), 200);
        assert_eq!(c.take(0, true), 100);
        assert_eq!(c.take(0, true), 0);
        assert_eq!(c.take(1, true), 300);
        assert_eq!(c.stats.references, 0);
        assert_eq!(c.stats.resident, 0);
        assert_eq!(c.stats.evictions, 3);
    }
}
