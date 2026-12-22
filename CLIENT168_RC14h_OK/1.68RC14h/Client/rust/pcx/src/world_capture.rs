// Diagnostic-only ordered world draw metadata. This is deliberately not a
// replayable GPU command buffer yet: legacy light, GDI, blits, unknown effects
// and actual pixel identity must be migrated before replacing CPU rendering.
use std::ffi::c_void;
const LIMIT:usize=8192;
const PHASES:usize=10;
const COMP_RAW:u32=1;
const COMP_NCK:u32=2;
const PRELIGHT:u32=1;
const BACKBUFFER:u32=2;
const CLIP:u32=1;
const WRAP:u32=2;
const SEMI:u32=4;
const MIRROR:u32=1;
const NO_CORRECTION:u32=2;

#[repr(C)]
#[derive(Clone,Copy,Debug,Default)]
pub struct Command {
    comp:u32,width:u32,height:u32,transparency:u32,trans_color:u32,fx:u32,alpha:u32,target:u32,geometry_flags:u32,name_tag:u32,
    x:i32,y:i32,off_x:i32,off_y:i32,
    clip:[i32;4],wrap:[i32;4],
}
#[repr(C)]
#[derive(Clone,Copy,Debug,Default)]
pub struct Summary {
    width:u32,height:u32,completed:u32,seen:u32,retained:u32,dropped:u32,phase_mask:u32,bad_phases:u32,
    raw:u32,nck:u32,other:u32,pre_light:u32,back_buffer:u32,other_target:u32,
    basic_raw:u32,basic_nck:u32,mirrored:u32,wrapped:u32,special:u32,clipped_out:u32,named:u32,
    phase_counts:[u32;PHASES],
    digest:u32,
}
struct Ordered {phase:u32,command:Command}
struct Frame {
    commands:Vec<Ordered>,
    phase:u32,
    phase_mask:u32,
    bad_phases:u32,
    seen:u32,
    width:u32,
    height:u32,
}
fn hash_word(mut hash:u32,word:u32)->u32 {
    for v in word.to_le_bytes() {hash=(hash^u32::from(v)).wrapping_mul(16777619);}
    hash
}
fn good_rect(r:[i32;4])->bool {r[0]<r[2] && r[1]<r[3]}
fn outside(c:&Command)->bool {
    if c.geometry_flags&CLIP==0 || c.geometry_flags&WRAP!=0 || !good_rect(c.clip) {return false;}
    let x=i64::from(c.x)+if c.fx&NO_CORRECTION!=0 {0} else {i64::from(c.off_x)};
    let y=i64::from(c.y)+if c.fx&NO_CORRECTION!=0 {0} else {i64::from(c.off_y)};
    x+i64::from(c.width)<=i64::from(c.clip[0]) || y+i64::from(c.height)<=i64::from(c.clip[1]) ||
    x>=i64::from(c.clip[2]) || y>=i64::from(c.clip[3])
}
impl Frame {
    fn new(width:u32,height:u32)->Option<Self> {
        if width==0 || height==0 || width>8192 || height>8192 {return None;}
        let mut commands=Vec::new();
        commands.try_reserve_exact(LIMIT).ok()?;
        Some(Self {commands,phase:0,phase_mask:1,bad_phases:0,seen:0,width,height})
    }
    fn phase(&mut self,phase:u32)->bool {
        if phase>=PHASES as u32 || phase<self.phase {
            self.bad_phases=self.bad_phases.saturating_add(1);return false;
        }
        self.phase=phase;
        self.phase_mask|=1<<phase;
        true
    }
    fn record(&mut self,command:Command)->bool {
        self.seen=self.seen.saturating_add(1);
        if self.commands.len()==LIMIT {return false;}
        self.commands.push(Ordered {phase:self.phase,command});
        true
    }
    fn summary(&self,complete:bool)->Summary {
        let retained=self.commands.len() as u32;
        let mut s=Summary {width:self.width,height:self.height,completed:u32::from(complete),
            seen:self.seen,retained,dropped:self.seen-retained,phase_mask:self.phase_mask,bad_phases:self.bad_phases,
            digest:2166136261,..Default::default()};
        for o in &self.commands {
            let c=&o.command;
            s.phase_counts[o.phase as usize]+=1;
            match c.comp {COMP_RAW=>s.raw+=1,COMP_NCK=>s.nck+=1,_=>s.other+=1}
            match c.target {PRELIGHT=>s.pre_light+=1,BACKBUFFER=>s.back_buffer+=1,_=>s.other_target+=1}
            if c.name_tag!=0 {s.named+=1;}
            if c.fx&MIRROR!=0 {s.mirrored+=1;}
            if c.geometry_flags&WRAP!=0 {s.wrapped+=1;}
            let special=c.fx&!NO_CORRECTION!=0 || c.geometry_flags&SEMI!=0 || c.alpha!=255 ||
                (c.comp==COMP_RAW && c.transparency>3);
            if special {s.special+=1;}
            let clipped=outside(c);
            if clipped {s.clipped_out+=1;}
            // Conservative candidates only, not proof a sprite can be moved
            // ahead of other CPU operations. No buffer or palette is retained.
            let simple=c.target==PRELIGHT && !special && !clipped &&
                c.width>0 && c.height>0 && c.width<=512 && c.height<=512 &&
                c.geometry_flags==CLIP && good_rect(c.clip);
            if simple {
                if c.comp==COMP_RAW {s.basic_raw+=1;}
                if c.comp==COMP_NCK {s.basic_nck+=1;}
            }
            // Stable order fingerprint; excludes addresses and pixel contents.
            // Include the observed target, geometry, flags and diagnostic name.
            for word in [o.phase,c.comp,c.width,c.height,c.transparency,c.trans_color,c.fx,c.alpha,
                         c.target,c.geometry_flags,c.name_tag,c.x as u32,c.y as u32,c.off_x as u32,c.off_y as u32] {
                s.digest=hash_word(s.digest,word);
            }
            for word in c.clip.into_iter().chain(c.wrap) {s.digest=hash_word(s.digest,word as u32);}
        }
        s
    }
}
fn valid_ptr<T>(p:*const T)->bool { !p.is_null() && (p as usize)%std::mem::align_of::<T>()==0 }

#[no_mangle]
pub extern "C" fn t5c_world_capture_begin(width:u32,height:u32)->*mut c_void {
    Frame::new(width,height).map_or(std::ptr::null_mut(),|f|Box::into_raw(Box::new(f)).cast())
}
// Handle is confined to the calling thread and owned by the scope until finish.
#[no_mangle]
pub unsafe extern "C" fn t5c_world_capture_phase(handle:*mut c_void,phase:u32)->i32 {
    if !valid_ptr(handle.cast::<Frame>()) {return 0;}
    i32::from(unsafe {&mut *handle.cast::<Frame>()}.phase(phase))
}
#[no_mangle]
pub unsafe extern "C" fn t5c_world_capture_record(handle:*mut c_void,command:*const Command)->i32 {
    if !valid_ptr(handle.cast::<Frame>()) || !valid_ptr(command) {return 0;}
    let copy=unsafe {*command};
    i32::from(unsafe {&mut *handle.cast::<Frame>()}.record(copy))
}
// Consumes the handle once, even if the caller supplied a bad output pointer.
#[no_mangle]
pub unsafe extern "C" fn t5c_world_capture_finish(handle:*mut c_void,complete:u32,summary:*mut Summary)->i32 {
    if !valid_ptr(handle.cast::<Frame>()) {return 0;}
    let frame=unsafe {Box::from_raw(handle.cast::<Frame>())};
    if !valid_ptr(summary) || complete>1 {return 0;}
    unsafe {summary.write(frame.summary(complete==1))};
    1
}
#[cfg(test)]
mod tests {
    use super::*;
    fn sprite(comp:u32,name_tag:u32)->Command {
        Command {comp,width:32,height:48,target:PRELIGHT,alpha:255,geometry_flags:CLIP,
            clip:[0,0,640,480],name_tag,..Default::default()}
    }
    #[test]
    fn order_phase_and_candidate_classification() {
        assert_eq!(std::mem::size_of::<Command>(),88);
        assert_eq!(std::mem::size_of::<Summary>(),128);
        let mut f=Frame::new(640,480).unwrap();
        let a=sprite(COMP_RAW,1); let b=sprite(COMP_NCK,2);
        assert!(f.phase(2));f.record(a);f.record(b);
        assert!(f.phase(5));f.record(Command {fx:MIRROR,..b});
        f.record(Command {geometry_flags:CLIP|WRAP,wrap:[0,0,32,32],..a});
        f.record(Command {geometry_flags:CLIP|SEMI,alpha:100,..a});
        f.record(Command {x:i32::MAX,..a});
        f.record(Command {target:BACKBUFFER,..b});
        assert!(f.phase(9));assert!(!f.phase(8));assert!(!f.phase(10));
        let s=f.summary(true);
        assert_eq!((s.seen,s.retained,s.dropped,s.raw,s.nck),(7,7,0,4,3));
        assert_eq!((s.basic_raw,s.basic_nck,s.special,s.mirrored,s.wrapped,s.clipped_out),(1,1,2,1,1,1));
        assert_eq!((s.pre_light,s.back_buffer,s.bad_phases),(6,1,2));
        assert_eq!((s.phase_counts[2],s.phase_counts[5],s.phase_counts[9]),(2,5,0));
        assert_eq!(s.phase_mask,1|1<<2|1<<5|1<<9);
        let mut other=Frame::new(640,480).unwrap();other.phase(2);other.record(b);other.record(a);
        let mut ordered=Frame::new(640,480).unwrap();ordered.phase(2);ordered.record(a);ordered.record(b);
        assert_ne!(other.summary(true).digest,ordered.summary(true).digest);
        assert_eq!(ordered.commands[0].command.name_tag,1);
    }
    #[test]
    fn bounded_overflow_and_incomplete_scope() {
        let mut f=Frame::new(1280,720).unwrap();
        for _ in 0..LIMIT {assert!(f.record(sprite(COMP_RAW,3)));}
        assert!(!f.record(sprite(COMP_NCK,4)));
        let s=f.summary(false);
        assert_eq!((s.completed,s.seen,s.retained,s.dropped),(0,LIMIT as u32+1,LIMIT as u32,1));
        assert_eq!(s.nck,0);
        assert!(Frame::new(0,1).is_none());
        assert!(Frame::new(8193,1).is_none());
    }
    #[test]
    fn ffi_owns_values_not_caller_storage() {
        let handle=t5c_world_capture_begin(640,480);
        assert!(!handle.is_null());
        let mut c=sprite(COMP_RAW,42);
        unsafe {
            assert_eq!(t5c_world_capture_phase(handle,5),1);
            assert_eq!(t5c_world_capture_record(handle,&c),1);
            c.comp=COMP_NCK;
            let mut s=Summary::default();
            assert_eq!(t5c_world_capture_finish(handle,1,&mut s),1);
            assert_eq!((s.raw,s.nck,s.basic_raw,s.completed),(1,0,1,1));
            assert_eq!(t5c_world_capture_record(std::ptr::null_mut(),&c),0);
            assert_eq!(t5c_world_capture_finish(std::ptr::null_mut(),1,&mut s),0);
        }
    }
}
