/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Private to lift_session.c. sample_lock owns the bounded FIFO; flushing also
 * owns profile_lock. Never wait for another writer on the sampling path.
 * At 5s cadence this buffers 160s; exhaustion is an explicit capture error.
 * A queued success means accepted, not durable. session_end drains before END.
 */
enum { SAMPLER_PENDING_CAP = 32, SAMPLER_PENDING_LINE = 8192 };
static struct { char data[SAMPLER_PENDING_LINE]; unsigned long size; int final, marked; uint64_t tick; }
    sampler_pending[SAMPLER_PENDING_CAP];
static unsigned sampler_pending_head, sampler_pending_count;
static int sampler_flush_locked(void) {
    int ok=1;
    while (sampler_pending_count) {
        unsigned i=sampler_pending_head;
        int wrote;
#ifdef LIFT_SAMPLER_MARKED
        if(sampler_pending[i].marked) {
            wrote=0;
            if(marked_bytes+sampler_pending[i].size<=1024*1024) {
                marked_bytes+=sampler_pending[i].size;
                wrote=telemetry_write(sampler_pending[i].data,sampler_pending[i].size);
            } else telemetry_error("marked_sampler_reserve",ENOSPC);
            if(!marked_done && sampler_pending[i].tick>marked_until && wrote) {
                marked_done=1;
                extern void lift_vc_present_close(void) __attribute__((weak));
                if(lift_vc_present_close)lift_vc_present_close();
            }
        } else
#endif
        wrote=append_profile_locked(sampler_pending[i].data,
                         sampler_pending[i].size,sampler_pending[i].final);
        sampler_pending_head=(i+1)%SAMPLER_PENDING_CAP;
        --sampler_pending_count;
        /* Do not retry a possibly partial failed write: preserve sticky error. */
        if(!wrote) {
            /* Remaining rows were formatted before sticky errno was set. Do not
             * publish them as apparently healthy intervals after an I/O fault. */
            sampler_pending_count=0;return 0;
        }
    }
    return ok;
}
static int sampler_submit(const char *data,unsigned long size,int final) {
    if(sampler_pending_count==SAMPLER_PENDING_CAP &&
       !__atomic_exchange_n(&profile_lock,1,__ATOMIC_ACQUIRE)) {
        int ok=sampler_flush_locked();unlock(&profile_lock);
        if(!ok)return 0;
    }
    if(size>=SAMPLER_PENDING_LINE || sampler_pending_count==SAMPLER_PENDING_CAP) {
        /* No profile_lock held: only atomic status, no formatter/SD recursion. */
        __atomic_store_n(&telemetry_errno,ENOBUFS,__ATOMIC_RELEASE);
        __atomic_store_n(&profile_io_error,1,__ATOMIC_RELEASE);
        return 0;
    }
    unsigned i=(sampler_pending_head+sampler_pending_count)%SAMPLER_PENDING_CAP;
    memcpy(sampler_pending[i].data,data,size);
    sampler_pending[i].size=size;sampler_pending[i].final=final;
    sampler_pending[i].tick=telemetry_tick;
#ifdef LIFT_SAMPLER_MARKED
    sampler_pending[i].marked=marked_until && !marked_done;
#endif
    ++sampler_pending_count;
    if(__atomic_exchange_n(&profile_lock,1,__ATOMIC_ACQUIRE)) return 1;
    int ok=sampler_flush_locked();
    unlock(&profile_lock);return ok;
}
