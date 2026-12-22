#include "lift_diag.h"
#include "lift_overlay.h"
#include <switch.h>
#include <stdio.h>
#include <stdint.h>

static unsigned g_clk[3], g_clk_rc = 0xffffffffu;
static void sample_clocks(void) {
 const PcvModuleId ids[3]={PcvModuleId_CpuBus,PcvModuleId_GPU,PcvModuleId_EMC};
 const PcvModule modules[3]={PcvModule_CpuBus,PcvModule_GPU,PcvModule_EMC};
 u32 hz[3]={0}; Result errors[3]={0}, clkrst_errors[3]={0}; Result ci=clkrstInitialize(), pi=0;
 if(R_SUCCEEDED(ci)) {
  for(unsigned i=0;i<3;i++){ClkrstSession session; errors[i]=clkrstOpenSession(&session,ids[i],3); if(R_SUCCEEDED(errors[i])) { errors[i]=clkrstGetClockRate(&session,&hz[i]); clkrstCloseSession(&session); }}
  clkrstExit();
 } else for(unsigned i=0;i<3;i++)errors[i]=ci;
 for(unsigned i=0;i<3;i++)clkrst_errors[i]=errors[i];
 if(R_FAILED(errors[0])||R_FAILED(errors[1])||R_FAILED(errors[2])) {
  pi=pcvInitialize(); if(R_SUCCEEDED(pi)) {for(unsigned i=0;i<3;i++)if(R_FAILED(errors[i]))errors[i]=pcvGetClockRate(modules[i],&hz[i]); pcvExit();} else for(unsigned i=0;i<3;i++)if(R_FAILED(errors[i]))errors[i]=pi;
 }
 Result result=0;for(unsigned i=0;i<3;i++){if(R_FAILED(errors[i])) {hz[i]=0; if(!result)result=errors[i];}__atomic_store_n(&g_clk[i],hz[i]/1000000u,__ATOMIC_RELAXED);}
 __atomic_store_n(&g_clk_rc,(unsigned)result,__ATOMIC_RELEASE);
 lift_overlay_log("LIFT_PERF CLOCK clkrst_init_rc=0x%x pcv_init_rc=0x%x clkrst_cpu_rc=0x%x clkrst_gpu_rc=0x%x clkrst_emc_rc=0x%x cpu_rc=0x%x gpu_rc=0x%x emc_rc=0x%x cpu_mhz=%u gpu_mhz=%u emc_mhz=%u",(unsigned)ci,(unsigned)pi,(unsigned)clkrst_errors[0],(unsigned)clkrst_errors[1],(unsigned)clkrst_errors[2],(unsigned)errors[0],(unsigned)errors[1],(unsigned)errors[2],hz[0]/1000000u,hz[1]/1000000u,hz[2]/1000000u);
}
uint64_t lift_overlay_clk_gpu_mhz(void) {return __atomic_load_n(&g_clk[1],__ATOMIC_RELAXED);}
void lift_perf_clock_format(char *out,size_t size) {
 snprintf(out,size,"clk_cpu_mhz=%u clk_gpu_mhz=%u clk_emc_mhz=%u clk_rc=0x%x",__atomic_load_n(&g_clk[0],__ATOMIC_RELAXED),__atomic_load_n(&g_clk[1],__ATOMIC_RELAXED),__atomic_load_n(&g_clk[2],__ATOMIC_RELAXED),__atomic_load_n(&g_clk_rc,__ATOMIC_ACQUIRE));
}
void lift_perf_boost_start(void) {
 Result rc=appletInitialize(); lift_overlay_log("LIFT_PERF appletInitialize rc=0x%x",(unsigned)rc);
 rc=appletSetCpuBoostMode(ApmCpuBoostMode_Normal); lift_overlay_log("LIFT_PERF start Normal rc=0x%x",(unsigned)rc); sample_clocks();
}
void lift_perf_note_open(const char *path) { (void)path; }
void lift_perf_overlay_tick(void) {
 static uint64_t last_clock,last_check; static int attempted=-1,active=-1;
 uint64_t now=armTicksToNs(armGetSystemTick());
 if(!last_clock || now-last_clock>=5000000000ull) {sample_clocks();last_clock=now;}
 if(last_check && now-last_check<100000000ull)return;
 last_check=now;
 unsigned mode=lift_overlay_apm_mode();if((int)mode==attempted)return;
 sample_clocks();
 /* Type2 and FastLoad lower GPU clocks on Switch 2; reject during gameplay. */
 Result rc=mode==0 ? appletSetCpuBoostMode(ApmCpuBoostMode_Normal) : (Result)0xffffffffu;
 if(mode==0 && R_SUCCEEDED(rc))active=0;
 lift_overlay_set_apm_result(active<0?3:active,(unsigned)rc);
 lift_overlay_log("OVERLAY APM ts=%llu requested=%u rc=0x%x",(unsigned long long)now,mode,(unsigned)rc);
 sample_clocks();attempted=(int)mode;
}
