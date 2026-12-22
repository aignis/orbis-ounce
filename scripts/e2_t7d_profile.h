/* Host-only probe, compiled into both sides of the Tier 2 comparison. */
struct e2_slow_entry { uint64_t site; const char *name; uint64_t count; };
static struct e2_slow_entry e2_slow[8192];
static void e2_slow_add(const char *name,uint64_t site) {
    if (!name) return;
    unsigned i=(unsigned)((site>>4)^(site>>17)) & 8191u;
    for (unsigned n=0;n<8192;n++,i=(i+1)&8191u) {
        if (!e2_slow[i].name) { e2_slow[i].site=site; e2_slow[i].name=name; }
        if (e2_slow[i].site==site && !strcmp(e2_slow[i].name,name)) { __atomic_fetch_add(&e2_slow[i].count,1,__ATOMIC_RELAXED); return; }
    }
}
extern unsigned long long lift_tier2_counts[7] __attribute__((weak));
void e2_t7d_report(void) {
    struct { const char *name; uint64_t count; } total[8192]; unsigned used=0;
    for (unsigned i=0;i<8192;i++) if (e2_slow[i].name) {
        unsigned j=0; while (j<used && strcmp(total[j].name,e2_slow[i].name)) j++;
        if (j==used) { total[used].name=e2_slow[i].name; total[used].count=0; used++; }
        total[j].count+=__atomic_load_n(&e2_slow[i].count,__ATOMIC_RELAXED);
    }
    for (unsigned i=0;i<10 && i<used;i++) {
        unsigned best=i; for (unsigned j=i+1;j<used;j++) if (total[j].count>total[best].count) best=j;
        const char *n=total[i].name; uint64_t c=total[i].count; total[i]=total[best];total[best].name=n;total[best].count=c;
        printf("E2_T7D_SLOW rank=%u name=%s calls=%llu\n",i+1,total[i].name,(unsigned long long)total[i].count);
    }
    static const char *const names[]={"threadid","timecounter","realloc","calloc","memcmp","strlen","wcslen"};
    for(unsigned i=0;i<7;i++) printf("E2_T7D_FAST name=%s calls=%llu\n",names[i],lift_tier2_counts?__atomic_load_n(&lift_tier2_counts[i],__ATOMIC_RELAXED):0ull);
    fflush(stdout);
}
