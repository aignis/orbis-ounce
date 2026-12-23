#include "lift_overlap.h"
#include "../../../../runtime/switch/source/o2o_config.h"
extern "C" void lift_async_present_handoff(void);
extern "C" void lift_async_present_complete_flip(void) __attribute__((weak));
extern "C" void me2_rlog_line(const char *s) __attribute__((weak));
static inline void me2_pres_crumb(uint64_t seq, const char *tag) {
 if (seq <= 2 && me2_rlog_line) me2_rlog_line(tag);
}
extern "C" uint64_t t8_take_draw_count(void) __attribute__((weak));
#include "t2736_hooks.h"
#include "t2004_owned_submit.h"
#include "t3059_present.h"
#include "blackbox116.h"
#include "candidate115.h"
#include "t1285_snapshot.h"
#include "t8_diag_switches.h"
#if defined(LIFT_EARLYFLIP_C2) && LIFT_EARLYFLIP_C2
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <semaphore>
extern "C" void lift_c2_take_stats(uint64_t* wait_a_ns, uint64_t* wait_a_max_ns, uint64_t* tr_labels,
                                   uint64_t* vo_inflight_max, uint64_t* flip_submit_ns,
                                   uint64_t* flip_submit_cnt) __attribute__((weak));
extern "C" int lift_c2_early_flip_active(void) __attribute__((weak));
#define LIFT_C2_T21_SITES 7u
extern "C" void lift_c2_take_t21_waits(uint64_t* out, uint32_t n) __attribute__((weak));
#if defined(ME1_OCCL_WAKE) && ME1_OCCL_WAKE
extern "C" void lift_c2_take_occl_wake_stats(uint64_t* event_wakes, uint64_t* timeout_wakes) __attribute__((weak));
#endif
#if defined(ME1_OCCL_NO_WAIT) && ME1_OCCL_NO_WAIT
extern "C" void lift_c2_take_occl_no_wait_stats(uint64_t* hit, uint64_t* vis, uint64_t* occl, uint64_t* no_hist, uint64_t* fb_q0) __attribute__((weak));
extern "C" void lift_c2_take_usleep_top(uint64_t* rips, uint64_t* calls, uint64_t* ns, uint32_t max_out, uint32_t* out_n) __attribute__((weak));
#endif
#endif
#ifdef ME1_CP_DIFF_BENCH
#include <cstring>
#ifdef __SWITCH__
#define u128 nx_u128
extern "C" {
#include <switch/crypto/sha256.h>
}
#undef u128
#endif
extern "C" {
void me1_cp_ab_set_capture_a(int enable);
void me1_cp_ab_snapshot_regs(void);
void me1_cp_ab_save_post_regs(void);
void me1_cp_ab_restore_post_regs(void);
void me1_cp_ab_replay_a(void);
uint64_t me1_cp_ab_hash_submits(void);
void me1_cp_ab_reset_vb_cache(void);
void me1_cp_ab_set_capture_b(int enable);
void me1_cp_ab_set_record_a_hashes(int enable);
void me1_cp_ab_replay_b(int record_hashes);
void me1_cp_ab_replay_b_ex(int record_hashes, int neg_mode);
uint32_t me1_cp_ab_get_draw_count(void);
void me1_cp_ab_get_neg_omitted(uint32_t* draws, uint32_t* disp);
int me1_cp_ab_get_rt_target(uint32_t* image_id, uint32_t* mip, uint32_t* slice);
int me1_cp_ab_compare_hashes(void);
void me1_cp_ab_get_inval_counters(uint64_t* unmap_gen, uint64_t* rs_miss,
                                  uint64_t* tc_epoch, uint64_t* rp_gen);
void me1_cp_ab_run_dirty_scanner_tick(void);
}
namespace {
std::atomic<bool> g_cp_ab_armed{false};
std::atomic<bool> g_cp_ab_done{false};
std::atomic<bool> g_cp_ab_capturing{false};
std::atomic<uint32_t> g_cp_ab_arm_frames{0};
}
#endif
#if defined(T8_OCCLUSION_QUERY)
#include "../10/t8_occlusion_query.h"
#endif
#ifndef T8B_SUBMIT_TEST
#include "t633_resolution_measure.h"
#include "t8_hud_measurements.h"
extern "C" unsigned lift_resolution_hud_status(void) __attribute__((weak));
namespace {
std::mutex hud_measurement_mutex;
T8HudMeasurements hud_measurement_cache;
uint64_t hud_sample_ns{}, hud_publish_ns{};
void PublishHudPass() {
 const auto& c=T633::collector;
 std::lock_guard lock(hud_measurement_mutex);
 if(c.count && c.samples[0].views) {
  const auto& p=c.samples[0]; const auto& v=p.viewport[0];
  hud_measurement_cache.scene_width=uint32_t(v.effective_w);
  hud_measurement_cache.scene_height=uint32_t(v.effective_h);
  hud_measurement_cache.scene_origin=3; // bounded first pass, never inferred scene
  hud_measurement_cache.draw_ordinal=p.ordinal; hud_sample_ns=p.ns;
  hud_measurement_cache.valid|=T8HudScene;
 }
}
}
extern "C" int t8_hud_measurements_snapshot(T8HudMeasurements* out) {
 if(!out || out->size!=sizeof(*out) || out->version!=1)return 0;
 std::lock_guard lock(hud_measurement_mutex); *out=hud_measurement_cache;
 const auto now=T8::Profile::Now();
 out->sample_age_ms=hud_sample_ns?(now-hud_sample_ns)/1000000:0;
 if(!hud_sample_ns || now-hud_sample_ns>15000000000ull)out->valid&=~T8HudScene;
 if(!hud_publish_ns || now-hud_publish_ns>3000000000ull)out->valid&=~31u;
 out->config_status=lift_resolution_hud_status?lift_resolution_hud_status():0;
 out->requested_height=lift_overlay_resolution_mode && lift_overlay_resolution_mode()?720:0;
 if(out->requested_height)out->valid|=T8HudRequested;
 return 1;
}

#endif
// SPDX-License-Identifier: GPL-3.0-or-later
// Bounded owned PM4 batches; CP FIFO tickets and GPU resource timelines are separate.
#ifdef T8B_SUBMIT_TEST
#include "backend_fixture.h"
#else
#ifdef __SWITCH__
#define u128 nx_u128
#include <switch.h>
#undef u128
#endif
#include <bit>
#include <thread>
#include <chrono>
#include "t521_vkpc_save.h"
#include <cerrno>
#include <cstdlib>
#include <cstdio>
#include <utility>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <semaphore>
#include <vector>
#include <deque>
#include <unistd.h>
#include "lift_videocore_abi.h"
#include "t8_guest_memory.h"
#include "common/elf_info.h"
#include "common/logging/log.h"
#include "common/path_util.h"
#include "t8_cache_io.h"
#include "core/memory.h"
#include "core/libraries/gnmdriver/gnmdriver_init.h"
#include "core/libraries/videoout/driver.h"
#include "sdl_window.h"
#include "video_core/amdgpu/liverpool.h"
#include "video_core/cache_storage.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_rasterizer.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/renderer_vulkan/vk_swapchain.h"
#include "commands116.h"
#include <vk_mem_alloc.h>
#include "t8_fps_hud.h"
#ifdef ME1_TUNE_MENU
#include "t4660_tune_overlay.h"
#endif
#include "t961_progress.h"
#include "t488_present_slots.h"
// Strong entry point allows archive verification of the T488 present policy.
extern "C" __attribute__((noinline)) bool t488_present_requires_finish(unsigned images, bool eop_finish) {
 return T488::RequiresFinish(images, eop_finish);
}
#include "t8_invalidation_queue.h"
#include "t8_frame_profile.h"
#define T8_CP_PROF_DEFINE_STATE
#include "t8_cp_scope_prof.h"
#include "t487_gpu_passes.h"
#include "t400_metrics.h"
#if ME1_FASE0_DIAG
extern "C" void lift_fase0_producer_dump(FILE* out, unsigned long long pub) __attribute__((weak));
namespace AmdGpu { void Fase0TakeCp(std::array<uint64_t, 6>& counts); }
namespace VideoCore { void Fase0SamplePages(uint64_t& compared, uint64_t& changed); }
namespace Vulkan {
void Fase0MarkPresent(Scheduler& scheduler, uint64_t tick);
void Fase0ConfirmPresent(Scheduler& scheduler, uint64_t tick, uint64_t publication);
std::string Fase0TakeGpu(Scheduler& scheduler);
}
#endif
#include <fcntl.h>
#include <unistd.h>
#ifndef T8_CP_PROF_DEFAULT
#define T8_CP_PROF_DEFAULT 0
#endif
static std::atomic<uint64_t> g_cp_prof_normandy_pubs{0};
static std::atomic<uint8_t> g_cp_prof_normandy_active{0};
extern "C" {
int lift_session_path(char* out, size_t capacity, const char* name) __attribute__((weak));
void lift_session_log_line(const char* line) __attribute__((weak));
const char* lift_session_build(void) __attribute__((weak));
const char* lift_session_run(void) __attribute__((weak));
int lift_session_append_profile(const char* data, unsigned long size, int final) __attribute__((weak));
uint64_t lift_capture_reserved_id(void) __attribute__((weak));
unsigned lift_capture_phase(void) __attribute__((weak));
}
#if defined(__GNUC__) || defined(__clang__)
#pragma weak lift_capture_ppm_prepare
#pragma weak lift_capture_ppm_peek
#pragma weak lift_capture_ppm_commit_request
#pragma weak lift_capture_ppm_store
#endif
extern "C" void t8_cp_prof_finalize_and_emit(void);
#ifdef ME1_F1_SH_GEN_VERIFY
extern "C" void t8_f1_sh_gen_verify_take(uint64_t* draws, uint64_t* would_skip,
                                         uint64_t* mismatches, uint64_t* shader_mm,
                                         uint64_t* state_mm,
                                         uint64_t* fail_mm) __attribute__((weak));
#endif
#ifdef ME1_ORBIS_RHI_P1B_MEASURE
extern "C" void orbis_rhi_p1b_take_stages(uint64_t* calls, uint64_t* eligible, uint64_t* hit1,
                                          uint64_t* hit64, uint64_t* epoch_miss, uint64_t* ns_total,
                                          uint64_t* ns_hit64,
                                          uint64_t* ns_key) __attribute__((weak));
extern "C" void orbis_rhi_p1b_take_tex(uint64_t* calls, uint64_t* eligible, uint64_t* hit1,
                                       uint64_t* hit64, uint64_t* epoch_miss,
                                       uint64_t* tsharp_hit64, uint64_t* ssharp_hit64,
                                       uint64_t* ns_total, uint64_t* ns_hit64,
                                       uint64_t* ns_key) __attribute__((weak));
extern "C" void orbis_rhi_p1b_take_buf(uint64_t* calls, uint64_t* eligible, uint64_t* hit1,
                                       uint64_t* hit64, uint64_t* epoch_miss, uint64_t* ns_total,
                                       uint64_t* ns_hit64,
                                       uint64_t* ns_key) __attribute__((weak));
#endif
#ifdef ME1_ORBIS_RHI_P1B_STAGES_VERIFY
extern "C" void orbis_rhi_p1b_stg_take(uint64_t* calls, uint64_t* eligible, uint64_t* hit1,
                                       uint64_t* hit64, uint64_t* miss, uint64_t* mismatches,
                                       uint64_t* mismatch_mask, uint64_t* mm_state,
                                       uint64_t* ns_total, uint64_t* ns_hit64,
                                       uint64_t* ns_key) __attribute__((weak));
#endif
#ifdef ME1_ORBIS_RHI_P1B_BINDTEX_VERIFY
extern "C" void orbis_rhi_p1b_tex_take(uint64_t* tot, uint64_t* el, uint64_t* h1, uint64_t* h64,
                                       uint64_t* miss, uint64_t* mismatches,
                                       uint64_t* mismatch_mask,
                                       uint64_t* kns) __attribute__((weak));
#endif
#include "t8_shutdown_guard.h"
#if !defined(__SWITCH__) && defined(T8B_NATIVE_DIAGNOSTICS)
void native_readback(const Vulkan::Instance&,Vulkan::Scheduler&,vk::Image,vk::Format,u32,u32,u64,u64,const char*);
#endif
extern "C" void lift_2c0_bind(const char*,int);
#include "t2004_owned_submit.h"
#include "t3059_present.h"
namespace {
void require(bool ok,const char* text){if(!ok)throw std::runtime_error(text);}
struct Registration {u64 address;Libraries::VideoOut::BufferAttributeGroup group;};
// Reinterpret VideoOut bytes on GPU by raw-copying into an image of the declared format.
// vkCmdCopyImage preserves bits for size-compatible color formats; blit then uses that format.
struct PresentImage {
 const Vulkan::Instance& instance; VkImage image{};VmaAllocation allocation{};
 vk::Format format;u32 width,height;
 PresentImage(const Vulkan::Instance& i,vk::Format f,u32 w,u32 h):instance(i),format(f),width(w),height(h){
  VkImageCreateInfo ci{.sType=VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,.imageType=VK_IMAGE_TYPE_2D,.format=VkFormat(f),.extent={w,h,1},.mipLevels=1,.arrayLayers=1,.samples=VK_SAMPLE_COUNT_1_BIT,.tiling=VK_IMAGE_TILING_OPTIMAL,.usage=VK_IMAGE_USAGE_TRANSFER_SRC_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT,.sharingMode=VK_SHARING_MODE_EXCLUSIVE,.initialLayout=VK_IMAGE_LAYOUT_UNDEFINED};
  VmaAllocationCreateInfo ai{.usage=VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
  require(vmaCreateImage(instance.GetAllocator(),&ci,&ai,&image,&allocation,nullptr)==VK_SUCCESS,"VideoOut image allocation failed");
 }
 ~PresentImage(){if(image)vmaDestroyImage(instance.GetAllocator(),image,allocation);}
};
// Existing diagnostic symbol; no renderer changes required in T376.
extern "C" uint64_t t33_cached_vma(void) __attribute__((weak));
struct HudStaging {
 const Vulkan::Instance& instance;
 VkBuffer buffer{};
 VmaAllocation allocation{};
 uint8_t* mapped=nullptr;
 T8::FpsHud::State state{};
 bool enabled=false;
 uint64_t sample_ns=0, idle_ticks=0, wait_ns=0, frame_ns=0;
 int sampled_core=-1;
 bool idle_valid=false;
 void sample(uint64_t now){
  if(sample_ns && now-sample_ns<T8::FpsHud::kUpdatePeriodNs)return;
  LiftVcProfile profile{};
  T8::Profile::snapshots.Read(profile);
  // GPUw is host time inside scheduler finish/wait, not GPU utilization.
  const uint64_t waits=profile.W_finish_ns;
  if(sample_ns){
   auto elapsed=now-sample_ns;
   state.gpu_percent=T8::FpsHud::Percent(waits>=wait_ns?waits-wait_ns:0,elapsed);
   auto frames=profile.F_ns>=frame_ns?profile.F_ns-frame_ns:0;
   auto blocked=waits>=wait_ns?waits-wait_ns:0;
   state.cpu_percent=T8::FpsHud::Percent(frames>blocked?frames-blocked:0,elapsed);
  }
#ifdef __SWITCH__
  // Idle ticks cover the caller's current core; discard migrated intervals.
  uint64_t idle=0;
  int core=svcGetCurrentProcessorNumber();
  bool valid=R_SUCCEEDED(svcGetInfo(&idle,InfoType_IdleTickCount,INVALID_HANDLE,TickCountInfo_Total));
  if(valid && idle_valid && core==sampled_core && sample_ns && idle>=idle_ticks){
   auto elapsed=now-sample_ns;
   auto idle_ns=armTicksToNs(idle-idle_ticks);
   state.cpu_percent=T8::FpsHud::Percent(elapsed>idle_ns?elapsed-idle_ns:0,elapsed);
  }
  sampled_core=core;idle_ticks=idle;idle_valid=valid;
#endif
  if(t33_cached_vma){state.vma_mib=t33_cached_vma()/(1024*1024);state.vma_valid=true;}
  sample_ns=now;wait_ns=waits;frame_ns=profile.F_ns;
 }

#ifdef ME1_TUNE_MENU
 T4660::TuneOverlay::RenderResult tune_cached{};
 uint64_t tune_drawn_rev=0;
 double tune_last_draw_s=0.0;
 vk::Extent2D tune_last_extent{};
 vk::Format tune_last_fmt{};
#endif
 bool ensure_buffer(){
  if(mapped && buffer)return true;
  VkBufferCreateInfo bi{.sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,.size=T8::FpsHud::kStagingBytes,.usage=VK_BUFFER_USAGE_TRANSFER_SRC_BIT,.sharingMode=VK_SHARING_MODE_EXCLUSIVE};
  VmaAllocationCreateInfo ai{.flags=VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT|VMA_ALLOCATION_CREATE_MAPPED_BIT,.usage=VMA_MEMORY_USAGE_AUTO};
  VmaAllocationInfo info{};
  if(vmaCreateBuffer(instance.GetAllocator(),&bi,&ai,&buffer,&allocation,&info)==VK_SUCCESS && info.pMappedData){
   mapped=static_cast<uint8_t*>(info.pMappedData);
   return true;
  }
  return false;
 }
 explicit HudStaging(const Vulkan::Instance& i,bool startup=false):instance(i),enabled(startup || T8::FpsHud::IsEnabledByEnv()){
  if(!enabled)return;
  if(!ensure_buffer())enabled=false;
 }
 ~HudStaging(){if(buffer)vmaDestroyBuffer(instance.GetAllocator(),buffer,allocation);}
 void record(vk::CommandBuffer cmd,vk::Image swap_img,vk::Extent2D extent,vk::Format fmt,const char* startup_text=nullptr){
#ifdef ME1_TUNE_MENU
  if(!startup_text && tune_menu_bridge_is_visible()){
   if(!ensure_buffer())return;
   bool bgra=false;
   if(T8::FpsHud::FormatSupportsCopy(VkFormat(fmt),bgra)){
    const uint64_t now_ns=T8::FpsHud::State::NowNs();
    const double now_s=static_cast<double>(now_ns)/1e9;
    TuneMenuUiSnapshot snap{};
    if(tune_menu_bridge_snapshot(&snap,now_s)){
     const bool need_raster=!tune_cached.active || snap.revision!=tune_drawn_rev ||
                            tune_last_extent.width!=extent.width || tune_last_extent.height!=extent.height ||
                            tune_last_fmt!=fmt || (now_s-tune_last_draw_s)>=0.1;
     if(need_raster){
      auto next=T4660::TuneOverlay::Rasterize(snap,extent.width,extent.height,bgra,mapped,T8::FpsHud::kStagingBytes);
      if(next.active){
       tune_cached=next;
       tune_drawn_rev=snap.revision;
       tune_last_draw_s=now_s;
       tune_last_extent=extent;
       tune_last_fmt=fmt;
       vmaFlushAllocation(instance.GetAllocator(),allocation,0,static_cast<VkDeviceSize>(tune_cached.total_bytes));
      }
     }
     if(tune_cached.active && tune_cached.region_count>0){
      const vk::ImageSubresourceRange range{vk::ImageAspectFlagBits::eColor,0,1,0,1};
      vk::ImageMemoryBarrier2 waw{.srcStageMask=vk::PipelineStageFlagBits2::eTransfer,.srcAccessMask=vk::AccessFlagBits2::eTransferWrite,.dstStageMask=vk::PipelineStageFlagBits2::eTransfer,.dstAccessMask=vk::AccessFlagBits2::eTransferWrite,.oldLayout=vk::ImageLayout::eTransferDstOptimal,.newLayout=vk::ImageLayout::eTransferDstOptimal,.image=swap_img,.subresourceRange=range};
      Blackbox116::Command(cmd).pipelineBarrier2(vk::DependencyInfo{.imageMemoryBarrierCount=1,.pImageMemoryBarriers=&waw});
      vk::BufferImageCopy regions[2]{};
      for(uint32_t i=0;i<tune_cached.region_count;++i){
       const auto& r=tune_cached.regions[i];
       regions[i].bufferOffset=r.buffer_offset;
       regions[i].bufferRowLength=r.width;
       regions[i].bufferImageHeight=r.height;
       regions[i].imageSubresource=vk::ImageSubresourceLayers{vk::ImageAspectFlagBits::eColor,0,0,1};
       regions[i].imageOffset=vk::Offset3D{r.dst_x,r.dst_y,0};
       regions[i].imageExtent=vk::Extent3D{r.width,r.height,1};
      }
      Blackbox116::Command(cmd).copyBufferToImage(vk::Buffer(buffer),swap_img,vk::ImageLayout::eTransferDstOptimal,{tune_cached.region_count,regions});
     }
     return;
    }
   }
  }
  tune_cached.active=false;
#endif
  if(!enabled || !mapped || !buffer)return;
  if(startup_text){
   bool bgra=false;require(T8::FpsHud::FormatSupportsCopy(VkFormat(fmt),bgra),"startup surface format unsupported");
   state.cached_rect=T8::FpsHud::ComputeRect(VkExtent2D{extent.width,extent.height},48,6);
   require(state.cached_rect.valid,"startup banner does not fit surface");
   T8::FpsHud::RasterizeBanner(mapped,state.cached_rect,startup_text,bgra);
   state.rasterized=true;
  }else{
   const auto now=T8::FpsHud::State::NowNs();sample(now);
   if(!state.UpdateAndRasterize(now,VkExtent2D{extent.width,extent.height},VkFormat(fmt),mapped))return;
  }
  if(state.rasterized)vmaFlushAllocation(instance.GetAllocator(),allocation,0,static_cast<VkDeviceSize>(state.cached_rect.w)*state.cached_rect.h*4u);
  const vk::ImageSubresourceRange range{vk::ImageAspectFlagBits::eColor,0,1,0,1};
  vk::ImageMemoryBarrier2 waw{.srcStageMask=vk::PipelineStageFlagBits2::eTransfer,.srcAccessMask=vk::AccessFlagBits2::eTransferWrite,.dstStageMask=vk::PipelineStageFlagBits2::eTransfer,.dstAccessMask=vk::AccessFlagBits2::eTransferWrite,.oldLayout=vk::ImageLayout::eTransferDstOptimal,.newLayout=vk::ImageLayout::eTransferDstOptimal,.image=swap_img,.subresourceRange=range};
  Blackbox116::Command(cmd).pipelineBarrier2(vk::DependencyInfo{.imageMemoryBarrierCount=1,.pImageMemoryBarriers=&waw});
  vk::BufferImageCopy region{};
  region.bufferOffset=0;
  region.bufferRowLength=state.cached_rect.w;
  region.bufferImageHeight=state.cached_rect.h;
  region.imageSubresource=vk::ImageSubresourceLayers{vk::ImageAspectFlagBits::eColor,0,0,1};
  region.imageOffset=vk::Offset3D{int32_t(state.cached_rect.x),int32_t(state.cached_rect.y),0};
  region.imageExtent=vk::Extent3D{state.cached_rect.w,state.cached_rect.h,1};
  Blackbox116::Command(cmd).copyBufferToImage(vk::Buffer(buffer),swap_img,vk::ImageLayout::eTransferDstOptimal,region);
 }
};
static vk::Format videoout_format(Libraries::VideoOut::PixelFormat f){
 switch(f){
 case Libraries::VideoOut::PixelFormat::A8R8G8B8Srgb:return vk::Format::eB8G8R8A8Srgb;
 case Libraries::VideoOut::PixelFormat::A8B8G8R8Srgb:return vk::Format::eR8G8B8A8Srgb;
 case Libraries::VideoOut::PixelFormat::A2R10G10B10:
 case Libraries::VideoOut::PixelFormat::A2R10G10B10Srgb:return vk::Format::eA2R10G10B10UnormPack32;
 default:throw std::invalid_argument("unsupported VideoOut format (HDR/PQ needs a color transform)");
 }
}
#ifdef ME1_TUNE_MENU
static bool save_tune_native_ppm(const void* pixels, uint32_t w, uint32_t h, unsigned fmt_kind) {
 if (!lift_session_path || !pixels || !w || !h || w > 8192u || h > 8192u) return false;
 char path[512]{};
 if (!lift_session_path(path, sizeof(path), "cap-tune-menu.ppm")) return false;
 const size_t count = size_t(w) * h;
 std::vector<uint8_t> rgb(count * 3u);
 const uint8_t* src = static_cast<const uint8_t*>(pixels);
 for (size_t i = 0; i < count; ++i) {
  const uint8_t* p = src + i * 4u;
  uint8_t* dst = rgb.data() + i * 3u;
  if (fmt_kind == LIFT_PPM_FMT_BGRA8) {
   dst[0] = p[2]; dst[1] = p[1]; dst[2] = p[0];
  } else if (fmt_kind == LIFT_PPM_FMT_A2R10G10B10) {
   const uint32_t v = uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
   dst[0] = uint8_t(((v >> 20) & 0x3FFu) >> 2);
   dst[1] = uint8_t(((v >> 10) & 0x3FFu) >> 2);
   dst[2] = uint8_t((v & 0x3FFu) >> 2);
  } else {
   dst[0] = p[0]; dst[1] = p[1]; dst[2] = p[2];
  }
 }
 int ok = 0;
 if (std::FILE* f = std::fopen(path, "wb")) {
  ok = (std::fprintf(f, "P6\n%u %u\n255\n", w, h) > 0) &&
       (std::fwrite(rgb.data(), 1, rgb.size(), f) == rgb.size()) &&
       (std::fflush(f) == 0) && (fsync(fileno(f)) == 0);
  if (std::fclose(f) != 0) ok = 0;
 }
 if (lift_session_log_line) {
  char line[256];
  std::snprintf(line, sizeof(line), "TUNE_MENU_NATIVE_PPM file=cap-tune-menu.ppm size=%ux%u fmt=%u ok=%d", w, h, fmt_kind, ok);
  lift_session_log_line(line);
 }
 return ok != 0;
}
#endif
struct PpmStagingSlot {
 VmaAllocator allocator{};
 VkBuffer buffer{};
 VmaAllocation allocation{};
 void* mapped{};
 size_t capacity{};
 uint32_t width{};
 uint32_t height{};
 unsigned fmt_kind{};
 LiftCapturePpmRequest req{};
 bool pending{};
 bool save_tramo{};
 bool save_tune_native{};
 bool ensure(const Vulkan::Instance& inst,size_t bytes){
  if(buffer && capacity>=bytes && mapped)return true;
  reset();
  if(!bytes)return false;
  auto alloc=inst.GetAllocator();
  VkBufferCreateInfo bi{.sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,.size=bytes,.usage=VK_BUFFER_USAGE_TRANSFER_DST_BIT,.sharingMode=VK_SHARING_MODE_EXCLUSIVE};
  VmaAllocationCreateInfo ai{.flags=VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT|VMA_ALLOCATION_CREATE_MAPPED_BIT,.usage=VMA_MEMORY_USAGE_AUTO_PREFER_HOST};
  VmaAllocationInfo info{};
  if(vmaCreateBuffer(alloc,&bi,&ai,&buffer,&allocation,&info)!=VK_SUCCESS || !info.pMappedData){
   if(buffer)vmaDestroyBuffer(alloc,buffer,allocation);
   buffer={};allocation={};return false;
  }
  allocator=alloc;mapped=info.pMappedData;capacity=bytes;return true;
 }
 void harvest(bool* tune_native_saved=nullptr, bool* tune_native_in_flight=nullptr){
  if(!pending)return;
  pending=false;
  const size_t bytes=size_t(width)*height*4;
  if(buffer && mapped && bytes && vmaInvalidateAllocation(allocator,allocation,0,bytes)==VK_SUCCESS){
   if(save_tramo && lift_capture_ppm_store)lift_capture_ppm_store(&req,mapped,width,height,fmt_kind);
#ifdef ME1_TUNE_MENU
   if(save_tune_native){
    const bool ok=save_tune_native_ppm(mapped,width,height,fmt_kind);
    if(tune_native_saved && ok)*tune_native_saved=true;
   }
#endif
  }
#ifdef ME1_TUNE_MENU
  if(save_tune_native && tune_native_in_flight)*tune_native_in_flight=false;
#endif
  save_tramo=false;
  save_tune_native=false;
 }
 void reset(){
  pending=false;
  save_tramo=false;
  save_tune_native=false;
  if(buffer && allocator)vmaDestroyBuffer(allocator,buffer,allocation);
  allocator={};buffer={};allocation={};mapped={};capacity=0;width=0;height=0;fmt_kind=0;req={};
 }
};
std::atomic<uint64_t> wait_gpu_idle_ns{}, finish_ns{}, wait_idle_ns{};
struct Context {
#ifdef __SWITCH__
 Frontend::WindowSDL window;
#else
 Frontend::WindowSDL& window;
 explicit Context(Frontend::WindowSDL& w):window(w){}
#endif
 Libraries::VideoOut::VideoOutPort port{};
 std::unique_ptr<Vulkan::Instance> instance;
 std::unique_ptr<Vulkan::Scheduler> scheduler;
 std::unique_ptr<AmdGpu::Liverpool> gpu;
 std::unique_ptr<Vulkan::Rasterizer> rasterizer;
 std::unique_ptr<Vulkan::Swapchain> swapchain;
 std::array<std::optional<Registration>,Libraries::VideoOut::MaxDisplayBuffers> buffers;
 std::array<std::unique_ptr<PresentImage>,2> output_slots;
 std::array<std::unique_ptr<HudStaging>,2> hud_slots;
 std::array<PpmStagingSlot,2> ppm_staging;
 T488::PresentSlots presents;
#if defined(LIFT_EARLYFLIP_C2) && LIFT_EARLYFLIP_C2
 struct C2FifoPresent {
  uint64_t seq{};
  uint64_t cp_ticket{};
  uint64_t cp_ns{};
  uint64_t draws{};
  uint64_t drain_cmds{};
  uint64_t c2_wait_us{};
  size_t slot{};
  bool ok{false};
  std::string error{};
  VideoCore::DirtyScanner::Counters dc{};
  std::binary_semaphore done{0};
 };
 std::mutex c2_mutex;
 std::condition_variable c2_cv;
 std::deque<std::shared_ptr<C2FifoPresent>> c2_fifo_queue;
 uint64_t c2_next_seq{1};
 uint64_t c2_worker_presented_seq{0};
 uint64_t c2_stat_frames{0};
 uint64_t c2_stat_cp_ns{0};
 uint64_t c2_stat_worker_wait_ns{0};
 uint64_t c2_stat_draws{0};
 uint64_t c2_stat_inflight_sum{0};
 uint64_t c2_stat_inflight_max{0};
 uint64_t c2_stat_drain_cmds{0};
 uint64_t c2_stat_c2_wait_us{0};
#endif
 std::unique_ptr<HudStaging> startup_hud;
 std::exception_ptr startup_error;
 uint64_t startup_ns{};
 bool startup_final=false;
 bool faulted=false;
 bool cache_boundary=false;
 bool tune_native_ppm_saved=false;
 bool tune_native_ppm_in_flight=false;
#if ME1_FASE0_DIAG
 std::array<uint64_t, 6> fase0_cp{};
 uint64_t fase0_frames{}, fase0_compared{}, fase0_changed{}, fase0_last_pub{};
 std::string fase0_log;

 std::string TakeFase0() {
  fase0_log += Vulkan::Fase0TakeGpu(*scheduler);
  if (fase0_frames) {
   char row[320];
   const double changed_pct = fase0_compared ? 100.0 * fase0_changed / fase0_compared : 0;
   std::snprintf(row, sizeof(row),
    "FASE0_CP last_pub=%llu pubs=%llu dcb=%llu dcb_bytes=%llu ccb=%llu ccb_bytes=%llu "
    "ib=%llu ib_bytes=%llu pages_compared=%llu pages_changed=%llu pages_changed_pct=%.3f\n",
    (unsigned long long)fase0_last_pub, (unsigned long long)fase0_frames,
    (unsigned long long)fase0_cp[0],
    (unsigned long long)fase0_cp[1], (unsigned long long)fase0_cp[2],
    (unsigned long long)fase0_cp[3], (unsigned long long)fase0_cp[4],
    (unsigned long long)fase0_cp[5], (unsigned long long)fase0_compared,
    (unsigned long long)fase0_changed, changed_pct);
   fase0_log += row;
  }
  fase0_cp.fill(0);
  fase0_frames = fase0_compared = fase0_changed = 0;
  return std::exchange(fase0_log, {});
 }
#endif
 std::jthread cache_writer;
 T2004::Queue<AmdGpu::Liverpool> pending;
 void wait_pending(){pending.Wait(*gpu);}
 void wait_pending(T3059::Frame& frame){frame.stage=2;pending.Wait(*gpu,[&](auto& g,uint64_t ticket){lift_joint_wait(ticket);return frame.WaitTicket(ticket,[&]{return g.WaitSubmitTicket(ticket);});});}
 void drain(){
  wait_pending();
  if(gpu){gpu->SubmitDone();
#ifdef T8_DRAIN_TEST
   std::optional<std::jthread> concurrent_done;
   if(std::getenv("T8_CONCURRENT_SUBMIT_DONE")) concurrent_done.emplace([p=gpu.get()]{std::this_thread::sleep_for(std::chrono::milliseconds(5));p->SubmitDone();});
#endif
   {T8::Profile::Scope timer{wait_gpu_idle_ns}; gpu->WaitGpuIdle();}
#ifdef T8_DRAIN_TEST
   if(concurrent_done) concurrent_done->join();
   if(gpu->DrainEarlyForTest()){std::fprintf(stderr,"T8_DRAIN_EARLY_RETURN\n");throw std::runtime_error("CP tail still active after WaitGpuIdle");}
#endif
  }if(rasterizer){
   auto callbacks_done=std::make_shared<std::binary_semaphore>(0);
   gpu->SendCommand<true>([&]{
    scheduler->DeferPriorityOperation([callbacks_done]{callbacks_done->release();});
    rasterizer->Flush();
   });
   callbacks_done->acquire();
   gpu->WaitGpuIdle();
   T8::Profile::Scope timer{finish_ns};rasterizer->Finish();
   presents.Drained();
  }
#if !defined(__SWITCH__) && defined(T8B_NATIVE_DIAGNOSTICS)
  std::fprintf(stderr,"T8B_DRAIN CPU_CP_IDLE GPU_DEVICE_IDLE\n");
#endif
 }
 ~Context(){if(cache_writer.joinable()){cache_writer.request_stop();cache_writer.join();}gpu.reset();startup_hud.reset();for(auto& h:hud_slots)h.reset();for(auto& p:ppm_staging)p.reset();for(auto& o:output_slots)o.reset();swapchain.reset();rasterizer.reset();scheduler.reset();instance.reset();}
};
// Constructor-thread only: no guest work has been released, no public ABI reentry.
static void startup_progress(void* opaque,const T791::Progress& progress,const char* phase) noexcept {
 auto& c=*static_cast<Context*>(opaque);
 if(c.startup_error)return;
 try {
  const bool final=T961::Final(T961::Classify(progress,phase));
  const auto now=T8::FpsHud::State::NowNs();
  if(!final && c.startup_ns && now-c.startup_ns<100000000ull)return;
  char text[384];T961::Text(text,sizeof text,progress,phase);
  const auto text_len=std::strlen(text);std::snprintf(text+text_len,sizeof(text)-text_len,"\n%s",T3059::status);
  auto& swapchain=*c.swapchain;auto& scheduler=*c.scheduler;
  require(swapchain.AcquireNextImage(),"startup swapchain acquisition failed");
  scheduler.EndRendering();auto cmd=scheduler.CommandBuffer();
  const vk::ImageSubresourceRange range{vk::ImageAspectFlagBits::eColor,0,1,0,1};
  vk::ImageMemoryBarrier2 barrier{.srcStageMask=vk::PipelineStageFlagBits2::eNone,.dstStageMask=vk::PipelineStageFlagBits2::eTransfer,.dstAccessMask=vk::AccessFlagBits2::eTransferWrite,.oldLayout=vk::ImageLayout::eUndefined,.newLayout=vk::ImageLayout::eTransferDstOptimal,.image=swapchain.Image(),.subresourceRange=range};
  Blackbox116::Command(cmd).pipelineBarrier2(vk::DependencyInfo{.imageMemoryBarrierCount=1,.pImageMemoryBarriers=&barrier});
  Blackbox116::Command(cmd).clearColorImage(swapchain.Image(),vk::ImageLayout::eTransferDstOptimal,vk::ClearColorValue(std::array<float,4>{0.02f,0.025f,0.04f,1.f}),range);
  c.startup_hud->record(cmd,swapchain.Image(),swapchain.GetExtent(),swapchain.GetSurfaceFormat().format,text);
  barrier.srcStageMask=vk::PipelineStageFlagBits2::eTransfer;barrier.srcAccessMask=vk::AccessFlagBits2::eTransferWrite;barrier.dstStageMask=vk::PipelineStageFlagBits2::eNone;barrier.dstAccessMask={};barrier.oldLayout=vk::ImageLayout::eTransferDstOptimal;barrier.newLayout=vk::ImageLayout::ePresentSrcKHR;
  Blackbox116::Command(cmd).pipelineBarrier2(vk::DependencyInfo{.imageMemoryBarrierCount=1,.pImageMemoryBarriers=&barrier});
  Vulkan::SubmitInfo submit{};submit.AddWait(swapchain.GetImageAcquiredSemaphore(),0);submit.AddSignal(swapchain.GetPresentReadySemaphore(),0);
  scheduler.Flush(submit);scheduler.Finish(); // startup staging reuse is synchronous
  {std::scoped_lock lock{Vulkan::Scheduler::submit_mutex};require(swapchain.Present(),"startup presentation failed");}
  c.startup_ns=now;c.startup_final=final;
 }catch(...){c.startup_error=std::current_exception();}
}
T8::InvalidationQueue invalidations;
std::atomic<uint64_t> api_fail{},api_wait{};
enum class ApiSite : uint8_t { RegisterBuffers, SubmitGfx, InvalidateOverflow, DrainCp,
 Init, EnqueuePresent, Present, DrawPipeBaseline, DrawPipeSummary, Shutdown, Count };
struct ApiSiteStats { std::atomic<uint64_t> fails{}, wait_ns{}; };
ApiSiteStats api_sites[static_cast<size_t>(ApiSite::Count)];
constexpr const char* api_site_names[] = {"register_buffers", "submit_gfx", "invalidate_overflow",
 "drain_cp", "lift_vc_init", "enqueue_present_fifo", "lift_vc_present_at", "draw_pipe_baseline", "draw_pipe_summary", "lift_vc_shutdown"};
void api_lock_top(char* out,size_t cap){
 size_t top=0;for(size_t i=1;i<static_cast<size_t>(ApiSite::Count);++i)
  if(api_sites[i].fails.load(std::memory_order_relaxed)>api_sites[top].fails.load(std::memory_order_relaxed))top=i;
 std::snprintf(out,cap,"api_top=%s api_top_fails=%llu api_top_wait_ns=%llu",api_site_names[top],
  (unsigned long long)api_sites[top].fails.load(std::memory_order_relaxed),
  (unsigned long long)api_sites[top].wait_ns.load(std::memory_order_relaxed));
}
uint64_t last_flip_ns=0;
struct ApiLock {
 std::unique_lock<std::mutex> lock;
 explicit ApiLock(std::mutex& mutex,ApiSite site):lock(mutex,std::defer_lock){
  lift_overlap_dependency(OV_API_BEGIN);
  if(lock.try_lock()){lift_overlap_event(OV_API_END,0);return;}
  const auto t=T8::Profile::Now();api_fail.fetch_add(1,std::memory_order_relaxed);
  lock.lock();lift_overlap_event(OV_API_END,0);const auto waited=T8::Profile::Now()-t;
  api_wait.fetch_add(waited,std::memory_order_relaxed);auto& stats=api_sites[static_cast<size_t>(site)];
  stats.fails.fetch_add(1,std::memory_order_relaxed);stats.wait_ns.fetch_add(waited,std::memory_order_relaxed);
 }
};
std::mutex api_mutex;
std::unique_ptr<Context> context;
void log_error(const char* op,const char* error){std::fprintf(stderr,"T8B_ERROR %s: %s\n",op,error);Common::Log::Flush();std::fflush(stderr);}
// Only this worker serializes vkpc.bin during execution. Snapshot at an API
// boundary with CP idle; filesystem work never owns api_mutex or runs on CP/GPU.
void start_cache_writer(Context& owner){
#if defined(__SWITCH__) || defined(ME1_PC_PIPELINE_CACHE_OVERLAY)
 owner.cache_writer=std::jthread([ptr=&owner](std::stop_token stop){
#ifdef __SWITCH__
  lift_2c0_bind("vkpc-save",0);
#endif
  T521::Cadence cadence(T8::Profile::Now());
  while(!stop.stop_requested()){
   std::this_thread::sleep_for(std::chrono::milliseconds(100));
   auto generation=T521::pipelines.load(std::memory_order_relaxed);
   auto now=T8::Profile::Now();
   std::vector<unsigned char> blob;std::filesystem::path dst;
   const auto begin=now;
   try{
    vk::PipelineCache handle{};vk::Device device{};size_t size=0;
    {
     std::unique_lock lock(api_mutex,std::try_to_lock);
     if(!lock || stop.stop_requested() || context.get()!=ptr || ptr->faulted || !ptr->cache_boundary || !ptr->pending.empty()){T521::Skip(T521::Reason::Busy);continue;}
     const auto dir=Storage::DataBase::Instance().Directory();
     if(dir.empty()){T521::Skip(T521::Reason::EmptyDirectory);continue;}dst=dir/"vkpc.bin";
     if(!cadence.Due(now,generation)){T521::Skip(generation<=cadence.saved_generation?T521::Reason::NoNewPipelines:T521::Reason::Interval);continue;}
     cadence.Attempt(now); // failures/oversized blobs also respect the interval
     handle=ptr->rasterizer->GetPipelineCache().Handle();if(!handle){T521::Skip(T521::Reason::NoHandle);continue;}
     device=ptr->instance->GetDevice();
     if(device.getPipelineCacheData(handle,&size,nullptr)!=vk::Result::eSuccess || size<32 || size>T8::Cache::MaxBlob){T521::Skip(T521::Reason::BlobError);continue;}
    }
    blob.resize(size); // allocation/zero-fill outside api_mutex
    {
     std::unique_lock lock(api_mutex,std::try_to_lock);
     if(!lock || stop.stop_requested() || context.get()!=ptr || ptr->faulted || !ptr->cache_boundary || !ptr->pending.empty()){T521::Skip(T521::Reason::Busy);continue;}
     ptr->cache_boundary=false;
     const auto rc=device.getPipelineCacheData(handle,&size,blob.data());
     if(rc!=vk::Result::eSuccess || size<32 || size>blob.size()){T521::Skip(T521::Reason::BlobError);continue;}
     generation=T521::pipelines.load(std::memory_order_relaxed);
    }
    blob.resize(size);
    auto cancelled=[](void* token){return static_cast<std::stop_token*>(token)->stop_requested();};
    if(T8::Cache::Write(dst,blob.data(),blob.size(),cancelled,&stop)){
     cadence.Saved(generation);T521::bytes.store(blob.size(),std::memory_order_relaxed);
     const auto elapsed=T8::Profile::Now()-begin;
     T521::save_ns.fetch_add(elapsed,std::memory_order_relaxed);
     T521::saves.fetch_add(1,std::memory_order_relaxed);
     T3985::Causes::Instance().vkpc_save.Add(elapsed);
    }else T521::Skip(T521::Reason::WriteError);
   }catch(const std::exception& error){T521::Skip(T521::Reason::WriteError);log_error("vkpc_periodic",error.what());}
  }
 });
#else
 (void)owner;
#endif
}
bool range(u64 addr,u64 size){
#ifdef __SWITCH__
 return addr>=Core::MemoryManager::ManagedMinimum && addr<=T8::guest_size && size<=T8::guest_size-addr;
#else
 return Core::Memory::Instance()->IsValidMapping(addr,size);
#endif
}
Context& active(){require(context && !context->faulted,"backend absent or faulted");return *context;}
template<class F> int invoke(const char* operation,ApiSite site,F&& function){
 char message[256]{};
 {ApiLock lock(api_mutex,site);
  try {function();return 0;}catch(const std::exception& error){std::snprintf(message,sizeof(message),"%s",error.what());}
 }
 T2736::Emit(RV_ERROR,nullptr,nullptr,nullptr,0,nullptr,0,0,0,8,message,std::strlen(message));T2736::Fail(8);
 T8::Profile::snapshots.Error(operation,message);return -EIO;
}
void clear_arena(){
#ifdef __SWITCH__
 T8::mapped.clear();T8::captured.clear();T8::guest_base=nullptr;T8::guest_size=0;
#endif
 Core::Memory::Instance()->SetRasterizer(nullptr);
}
// GPU conversion is format-driven, never a CPU R/B swap or per-capture fixup.
static PresentImage& prepare_output(Context& c,VideoCore::Image& image,vk::Format format,size_t slot){
 require(image.info.num_bits==32 && image.info.num_samples==1,"VideoOut transfer requires a 32-bit single-sample image");
 auto w=image.info.size.width,h=image.info.size.height;
 auto& output_slot=c.output_slots[slot];
 if(!output_slot || output_slot->width!=w || output_slot->height!=h || output_slot->format!=format)output_slot=std::make_unique<PresentImage>(*c.instance,format,w,h);
 auto& output=*output_slot;auto& scheduler=*c.scheduler;scheduler.EndRendering();auto cmd=scheduler.CommandBuffer();
 image.Transit(vk::ImageLayout::eTransferSrcOptimal,vk::AccessFlagBits2::eTransferRead,{},cmd);
 const vk::ImageSubresourceRange range{vk::ImageAspectFlagBits::eColor,0,1,0,1};
 vk::ImageMemoryBarrier2 barrier{.srcStageMask=vk::PipelineStageFlagBits2::eNone,.dstStageMask=vk::PipelineStageFlagBits2::eTransfer,.dstAccessMask=vk::AccessFlagBits2::eTransferWrite,.oldLayout=vk::ImageLayout::eUndefined,.newLayout=vk::ImageLayout::eTransferDstOptimal,.image=vk::Image(output.image),.subresourceRange=range};
 Blackbox116::Command(cmd).pipelineBarrier2(vk::DependencyInfo{.imageMemoryBarrierCount=1,.pImageMemoryBarriers=&barrier});
 vk::ImageCopy copy{.srcSubresource={vk::ImageAspectFlagBits::eColor,0,0,1},.dstSubresource={vk::ImageAspectFlagBits::eColor,0,0,1},.extent={w,h,1}};
 Blackbox116::Command(cmd).copyImage(image.GetImage(),vk::ImageLayout::eTransferSrcOptimal,vk::Image(output.image),vk::ImageLayout::eTransferDstOptimal,copy);
 barrier.srcStageMask=vk::PipelineStageFlagBits2::eTransfer;barrier.srcAccessMask=vk::AccessFlagBits2::eTransferWrite;barrier.dstAccessMask=vk::AccessFlagBits2::eTransferRead;barrier.oldLayout=vk::ImageLayout::eTransferDstOptimal;barrier.newLayout=vk::ImageLayout::eTransferSrcOptimal;
 Blackbox116::Command(cmd).pipelineBarrier2(vk::DependencyInfo{.imageMemoryBarrierCount=1,.pImageMemoryBarriers=&barrier});return output;
}
// Inherited SendCommand<true> may allocate a command queue node. Do not claim
// this channel is allocation-free: exceptions fault the context and teardown drains.
static void run_on_gpu(Context& c,auto&& fn){
 std::exception_ptr ep;
 c.gpu->SendCommand<true>([&]{try{fn();}catch(...){ep=std::current_exception();}});
 if(ep)std::rethrow_exception(ep);
}
#if defined(LIFT_EARLYFLIP_C2) && LIFT_EARLYFLIP_C2
static void apply_batch_on_cp(Context& c,const T8::InvalidationQueue::Range* ranges,size_t count){
 for(size_t i=0;i<count;i++){
  const auto& r=ranges[i];
  if(!range(r.begin,r.end-r.begin)){c.faulted=true;throw std::runtime_error("queued invalidation outside arena backing");}
  c.rasterizer->InvalidateMemory(r.begin,r.end-r.begin);
 }
}
#endif
static void apply_invalidations(Context& c,bool close=false){
#if defined(LIFT_EARLYFLIP_C2) && LIFT_EARLYFLIP_C2
 // The C2 present task runs on the CP. A guest thread keeps inval_batch_mutex while it waits for
 // the CP to apply its batch, so the CP must never take that mutex: it has its own storage.
 if(c.gpu->IsOnGpuThread()){
  static T8::InvalidationQueue::Batch cp_batch; // CP thread only
  invalidations.TakeInto(cp_batch,close);
  if(cp_batch.failed){c.faulted=true;throw std::runtime_error("invalidation outside arena backing");}
  apply_batch_on_cp(c,cp_batch.ranges.data(),cp_batch.count);
  return;
 }
#endif
#if T8_INVAL_QUEUE_LARGE
 // Avoid 64 KiB stack allocation on guest/CP threads.
 static std::mutex inval_batch_mutex;
 std::scoped_lock batch_lk(inval_batch_mutex);
 static T8::InvalidationQueue::Batch batch;
 invalidations.TakeInto(batch,close);
#else
 auto batch=invalidations.Take(close);
#endif
 if(batch.failed){c.faulted=true;throw std::runtime_error("invalidation outside arena backing");}
 if(!batch.count)return;
 auto apply_batch=[&]{
  for(size_t i=0;i<batch.count;i++){
   const auto& r=batch.ranges[i];
   if(!range(r.begin,r.end-r.begin)){c.faulted=true;throw std::runtime_error("queued invalidation outside arena backing");}
   c.rasterizer->InvalidateMemory(r.begin,r.end-r.begin);
  }
 };
 try {
  if(c.gpu->IsOnGpuThread())apply_batch();
  else run_on_gpu(c,apply_batch);
 } catch(...) { c.faulted=true; throw; }
}
#if defined(LIFT_EARLYFLIP_C2) && LIFT_EARLYFLIP_C2
// Guest submit with C2 active: the pending invalidations travel in the CP FIFO, right before the
// submission they belong to. The guest does not wait for the CP, which is still on the last frame.
static void queue_invalidations(Context& c){
 std::vector<T8::InvalidationQueue::Range> ranges;
 {
  static std::mutex take_mutex;
  static T8::InvalidationQueue::Batch taken;
  std::scoped_lock lk(take_mutex);
  invalidations.TakeInto(taken);
  if(taken.failed){c.faulted=true;throw std::runtime_error("invalidation outside arena backing");}
  if(!taken.count)return;
  ranges.assign(taken.ranges.begin(),taken.ranges.begin()+taken.count);
 }
 c.gpu->SubmitFifoPrologue([&c,ranges=std::move(ranges)]{
  try{apply_batch_on_cp(c,ranges.data(),ranges.size());}
  catch(const std::exception& e){
   c.faulted=true;
   char line[256];
   std::snprintf(line,sizeof(line),"C2_INVAL_FAIL err=%s",e.what());
   if(lift_session_log_line)lift_session_log_line(line);
  }
 });
}
#endif
extern "C" void lift_capture_observe_phase(unsigned,uint64_t);
#ifdef LIFT_PROFILE_ME2
extern "C" void me2_rlog_line(const char*) __attribute__((weak));
#endif
static void output_buffer(Context& c,u32 index,const char* diagnostic,bool display,bool* image_presented=nullptr,uint64_t* host_sequence=nullptr){
 static bool menu_witness=false;if(!menu_witness){menu_witness=true;lift_capture_observe_phase(0,T8::FpsHud::State::NowNs());}
 require(index<c.buffers.size() && c.buffers[index].has_value(),"unregistered present index");
 const auto& r=*c.buffers[index];
 const size_t slot=c.presents.Slot();
 // Wait on the submission that last used this slot before changing any resource.
 c.presents.Acquire([&](u64 tick){run_on_gpu(c,[&]{c.scheduler->Wait(tick);});});
 c.ppm_staging[slot].harvest(&c.tune_native_ppm_saved,&c.tune_native_ppm_in_flight);
 PresentImage* out_ptr=nullptr;
 run_on_gpu(c,[&]{
  VideoCore::TextureCache::ImageDesc desc(r.group,r.address);auto& cache=c.rasterizer->GetTextureCache();auto id=cache.FindImage(desc);cache.UpdateImage(id);auto& image=cache.GetImage(id);
  auto& out=prepare_output(c,image,videoout_format(r.group.attrib.pixel_format),slot);auto& scheduler=*c.scheduler;
  out_ptr=&out;
#ifdef LIFT_PROFILE_ME2
  {
   static unsigned me2_out_n = 0;
   const unsigned n = ++me2_out_n;
   if (n == 1 || n == 30 || n == 120 || n == 250 || n == 400 || n == 550 || n == 700) {
    if (me2_rlog_line) {
     char ob[224];
     std::snprintf(ob, sizeof ob,
                   "ME2_OUT_IMG n=%u idx=%u addr=0x%llx img_id=%u img_fmt=%u out_fmt=%u out=%ux%u gsz=%u",
                   n, index, (unsigned long long)r.address, id.index,
                   (unsigned)image.info.pixel_format, (unsigned)out.format,
                   out.width, out.height, (unsigned)image.info.guest_size);
     me2_rlog_line(ob);
    }
   }
  }
#endif
#ifdef T8B_NATIVE_DIAGNOSTICS
  std::fprintf(stderr,"T8_DRAIN_IMAGE op=%s image_id=%u uid=%llu guest=%llx src_fmt=%u out_fmt=%u image=%llx cmdbuf=%llx\n",diagnostic,id.index,(unsigned long long)image.image_uid,(unsigned long long)r.address,unsigned(image.info.pixel_format),unsigned(out.format),(unsigned long long)std::bit_cast<uint64_t>(VkImage(image.GetImage())),(unsigned long long)std::bit_cast<uint64_t>(VkCommandBuffer(scheduler.CommandBuffer())));
#endif
#if !defined(__SWITCH__) && defined(T8B_NATIVE_DIAGNOSTICS)
  native_readback(*c.instance,scheduler,vk::Image(out.image),out.format,out.width,out.height,r.address,image.info.guest_size,diagnostic);
#endif
 });
 if(!display)return;
 auto& out=*out_ptr;
 auto& swapchain=*c.swapchain;require(swapchain.AcquireNextImage(),"swapchain acquisition failed");
 LiftCapturePpmRequest ppm_req{};
 bool record_ppm=false;
 bool capture_swapchain_with_menu=true;
 bool want_tune_native=false;
#ifdef ME1_TUNE_MENU
 want_tune_native=tune_menu_bridge_show_flag_active() && tune_menu_bridge_is_open() && !c.tune_native_ppm_saved && !c.tune_native_ppm_in_flight;
#endif
 const auto dst=swapchain.GetExtent();
 const unsigned cap_w=capture_swapchain_with_menu?dst.width:out.width;
 const unsigned cap_h=capture_swapchain_with_menu?dst.height:out.height;
 const vk::Format cap_fmt=capture_swapchain_with_menu?swapchain.GetSurfaceFormat().format:out.format;
 if((lift_capture_ppm_peek || want_tune_native) && cap_w && cap_h && cap_w<=8192 && cap_h<=8192){
  const uint64_t now_ns=T8::FpsHud::State::NowNs();
  const uint64_t mark_ns=lift_capture_reserved_id?lift_capture_reserved_id():0;
  const unsigned phase=lift_capture_phase?lift_capture_phase():0;
  unsigned fmt_kind=LIFT_PPM_FMT_RGBA8;
  bool fmt_ok=true;
  if(cap_fmt==vk::Format::eB8G8R8A8Srgb || cap_fmt==vk::Format::eB8G8R8A8Unorm)fmt_kind=LIFT_PPM_FMT_BGRA8;
  else if(cap_fmt==vk::Format::eR8G8B8A8Srgb || cap_fmt==vk::Format::eR8G8B8A8Unorm)fmt_kind=LIFT_PPM_FMT_RGBA8;
  else if(cap_fmt==vk::Format::eA2R10G10B10UnormPack32)fmt_kind=LIFT_PPM_FMT_A2R10G10B10;
  else fmt_ok=false;
  const size_t bytes=size_t(cap_w)*cap_h*4;
  const bool want_tramo=fmt_ok && lift_capture_ppm_peek && lift_capture_ppm_peek(now_ns,mark_ns,phase,&ppm_req);
  if(fmt_ok && (want_tramo || want_tune_native)){
   auto& ps=c.ppm_staging[slot];
   if(ps.ensure(*c.instance,bytes)){ps.width=cap_w;ps.height=cap_h;ps.fmt_kind=fmt_kind;ps.save_tramo=want_tramo;ps.save_tune_native=want_tune_native;record_ppm=true;}
  }
 }
#if ME1_FASE0_DIAG
 uint64_t fase0_present_tick{};
#endif
 run_on_gpu(c,[&]{
  auto& scheduler=*c.scheduler;scheduler.EndRendering();auto cmd=scheduler.CommandBuffer();
  const vk::ImageSubresourceRange range{vk::ImageAspectFlagBits::eColor,0,1,0,1};
  vk::ImageMemoryBarrier2 barrier{.srcStageMask=vk::PipelineStageFlagBits2::eNone,.dstStageMask=vk::PipelineStageFlagBits2::eTransfer,.dstAccessMask=vk::AccessFlagBits2::eTransferWrite,.oldLayout=vk::ImageLayout::eUndefined,.newLayout=vk::ImageLayout::eTransferDstOptimal,.image=swapchain.Image(),.subresourceRange=range};
  Blackbox116::Command(cmd).pipelineBarrier2(vk::DependencyInfo{.imageMemoryBarrierCount=1,.pImageMemoryBarriers=&barrier});
  vk::ImageBlit blit{};blit.srcSubresource={vk::ImageAspectFlagBits::eColor,0,0,1};blit.dstSubresource=blit.srcSubresource;blit.srcOffsets[1]=vk::Offset3D{int(out.width),int(out.height),1};blit.dstOffsets[1]=vk::Offset3D{int(dst.width),int(dst.height),1};
  Blackbox116::Command(cmd).blitImage(vk::Image(out.image),vk::ImageLayout::eTransferSrcOptimal,swapchain.Image(),vk::ImageLayout::eTransferDstOptimal,blit,vk::Filter::eLinear);
  if(record_ppm && !capture_swapchain_with_menu){
   auto& ps=c.ppm_staging[slot];
   const size_t bytes=size_t(ps.width)*ps.height*4;
   vk::BufferImageCopy copy{.imageSubresource={vk::ImageAspectFlagBits::eColor,0,0,1},.imageExtent={ps.width,ps.height,1}};
   Blackbox116::Command(cmd).copyImageToBuffer(vk::Image(out.image),vk::ImageLayout::eTransferSrcOptimal,vk::Buffer(ps.buffer),copy);
   vk::BufferMemoryBarrier2 host_barrier{.srcStageMask=vk::PipelineStageFlagBits2::eTransfer,.srcAccessMask=vk::AccessFlagBits2::eTransferWrite,.dstStageMask=vk::PipelineStageFlagBits2::eHost,.dstAccessMask=vk::AccessFlagBits2::eHostRead,.buffer=vk::Buffer(ps.buffer),.offset=0,.size=bytes};
   Blackbox116::Command(cmd).pipelineBarrier2(vk::DependencyInfo{.bufferMemoryBarrierCount=1,.pBufferMemoryBarriers=&host_barrier});
  }
  auto& hud=c.hud_slots[slot];
  if(!hud)hud=std::make_unique<HudStaging>(*c.instance);
  hud->record(cmd,swapchain.Image(),dst,swapchain.GetSurfaceFormat().format);
  if(record_ppm && capture_swapchain_with_menu){
   barrier.srcStageMask=vk::PipelineStageFlagBits2::eTransfer;barrier.srcAccessMask=vk::AccessFlagBits2::eTransferWrite;barrier.dstStageMask=vk::PipelineStageFlagBits2::eTransfer;barrier.dstAccessMask=vk::AccessFlagBits2::eTransferRead;barrier.oldLayout=vk::ImageLayout::eTransferDstOptimal;barrier.newLayout=vk::ImageLayout::eTransferSrcOptimal;
   Blackbox116::Command(cmd).pipelineBarrier2(vk::DependencyInfo{.imageMemoryBarrierCount=1,.pImageMemoryBarriers=&barrier});
   auto& ps=c.ppm_staging[slot];
   const size_t bytes=size_t(ps.width)*ps.height*4;
   vk::BufferImageCopy copy{.imageSubresource={vk::ImageAspectFlagBits::eColor,0,0,1},.imageExtent={ps.width,ps.height,1}};
   Blackbox116::Command(cmd).copyImageToBuffer(swapchain.Image(),vk::ImageLayout::eTransferSrcOptimal,vk::Buffer(ps.buffer),copy);
   vk::BufferMemoryBarrier2 host_barrier{.srcStageMask=vk::PipelineStageFlagBits2::eTransfer,.srcAccessMask=vk::AccessFlagBits2::eTransferWrite,.dstStageMask=vk::PipelineStageFlagBits2::eHost,.dstAccessMask=vk::AccessFlagBits2::eHostRead,.buffer=vk::Buffer(ps.buffer),.offset=0,.size=bytes};
   Blackbox116::Command(cmd).pipelineBarrier2(vk::DependencyInfo{.bufferMemoryBarrierCount=1,.pBufferMemoryBarriers=&host_barrier});
   barrier.srcStageMask=vk::PipelineStageFlagBits2::eTransfer;barrier.srcAccessMask=vk::AccessFlagBits2::eTransferRead;barrier.dstStageMask=vk::PipelineStageFlagBits2::eNone;barrier.dstAccessMask={};barrier.oldLayout=vk::ImageLayout::eTransferSrcOptimal;barrier.newLayout=vk::ImageLayout::ePresentSrcKHR;
   Blackbox116::Command(cmd).pipelineBarrier2(vk::DependencyInfo{.imageMemoryBarrierCount=1,.pImageMemoryBarriers=&barrier});
  }else{
   barrier.srcStageMask=vk::PipelineStageFlagBits2::eTransfer;barrier.srcAccessMask=vk::AccessFlagBits2::eTransferWrite;barrier.dstStageMask=vk::PipelineStageFlagBits2::eNone;barrier.dstAccessMask={};barrier.oldLayout=vk::ImageLayout::eTransferDstOptimal;barrier.newLayout=vk::ImageLayout::ePresentSrcKHR;
   Blackbox116::Command(cmd).pipelineBarrier2(vk::DependencyInfo{.imageMemoryBarrierCount=1,.pImageMemoryBarriers=&barrier});
  }
  Vulkan::SubmitInfo submit{};
  submit.AddWait(swapchain.GetImageAcquiredSemaphore(),0);
  submit.AddSignal(swapchain.GetPresentReadySemaphore(),0);
  const u64 submit_tick=scheduler.CurrentTick();
#if ME1_FASE0_DIAG
  fase0_present_tick=submit_tick;
#ifndef ME1_FASE0_NO_GPU
  Vulkan::Fase0MarkPresent(scheduler, submit_tick);
#endif
#endif
  scheduler.Flush(submit);
  c.presents.Submitted(submit_tick);
  if(record_ppm){
   c.ppm_staging[slot].req=ppm_req;
   c.ppm_staging[slot].pending=true;
   if(c.ppm_staging[slot].save_tramo && lift_capture_ppm_commit_request)lift_capture_ppm_commit_request(&ppm_req);
   if(c.ppm_staging[slot].save_tune_native)c.tune_native_ppm_in_flight=true;
  }
  if(t488_present_requires_finish(swapchain.GetImageCount(),T8::Diag::Get(T8_DIAG_EOP)==T8_EOP_FINISH)){ T8::Profile::FinishScope site{T8::Profile::FinishSite::Present}; scheduler.Finish(); c.presents.Drained(); }
 });
 {
  std::scoped_lock lock{Vulkan::Scheduler::submit_mutex};
  const bool presented = swapchain.Present();
#if ME1_FASE0_DIAG
#ifndef ME1_FASE0_NO_GPU
  Vulkan::Fase0ConfirmPresent(*c.scheduler, fase0_present_tick,
                            presented && host_sequence ? *host_sequence + 1 : 0);
#endif
#endif
  require(presented,"swapchain presentation failed");
  if(image_presented)*image_presented=true;
  if(host_sequence)++*host_sequence;
 }
 if(c.hud_slots[slot])c.hud_slots[slot]->state.Presented(T8::FpsHud::State::NowNs());
 c.presents.Presented();
 c.startup_hud.reset(); // last startup image remains displayed until this first guest frame
}
} // namespace
extern "C" void lift_vk_api_lock_top(char* out,size_t cap){api_lock_top(out,cap);}
extern "C" int lift_vc_init(void* native_window,uint32_t width,uint32_t height,void* guest_base,size_t guest_size){
 ApiLock lock(api_mutex,ApiSite::Init);
 if(context)return -EBUSY;
 t8_diag_reset();
 if(!native_window || !width || !height || guest_size<=0x400000 || guest_size>0x100000000ULL || (reinterpret_cast<uintptr_t>(guest_base)&0xffff) || (guest_size&0xffff))return -EINVAL;
#ifdef __SWITCH__
 if(!guest_base)return -EINVAL;
#endif
 try {
  T521::pipelines=0;T521::saves=0;T521::save_ns=0;T521::bytes=0;
#ifdef __SWITCH__
  std::filesystem::create_directories(O2O_CACHE_DIR);Common::Log::Setup("t8b");
  T8::guest_base=static_cast<u8*>(guest_base);T8::guest_size=guest_size;
  // Initial ABI exposes contiguous arena BACKING, not a live guest mapping table.
  T8::mapped={{Core::MemoryManager::ManagedMinimum,guest_size}};T8::captured.clear();
#else
  // PC replay uses T5's real identity-mapped MemoryManager, already created by caller.
  require(!guest_base,"native replay requires identity guest addresses");
#endif
#ifdef __SWITCH__
  Common::PSFAttributes attributes{};attributes.raw=545259552;
  Common::ElfInfo::Instance().InitializeForReplay(0x08008011,0x08008000,attributes,"CUSA19500","Mass Effect","01.00");
  auto next=std::make_unique<Context>();next->window.width=width;next->window.height=height;next->window.nwindow=static_cast<NWindow*>(native_window);
#else
  auto next=std::make_unique<Context>(*static_cast<Frontend::WindowSDL*>(native_window));
#endif
  T1285::Freeze("sdmc:/switch/me1-imported-snapshot.cfg");
  char present_path[1024];T3059::Start(lift_session_path(present_path,sizeof(present_path),"present-waits.jsonl")?present_path:nullptr);
  char path116[1024];
  if(lift_session_path(path116,sizeof(path116),"candidate116-blackbox.bin")) Blackbox116::Start(path116);
  char path1354[1024];if(lift_session_path(path1354,sizeof(path1354),"candidate1354-va.log")) VA1354::Start(path1354);
  VA1354::FreezeGuard("sdmc:/switch/me1-sparse-guard.cfg");
  Candidate115::Freeze("sdmc:/switch/me1-115-a.cfg", "sdmc:/switch/me1-115-b.cfg");
  Candidate115::Evidence("115 copy frozen enabled=%u default=OFF robustness2=exact104\n",unsigned(T1285::enabled));
  {
    bool cp_prof_on = (T8_CP_PROF_DEFAULT != 0);
    if (!cp_prof_on) {
      if (std::FILE* f = std::fopen("sdmc:/switch/me1-cp-prof.cfg", "r")) {
        char c = 0;
        const size_t n = std::fread(&c, 1, 1, f);
        std::fclose(f);
        if (n == 1 && (c == '1' || c == 'y' || c == 'Y')) { cp_prof_on = true; }
      }
    }
    T8::CpProf::SetEnabled(cp_prof_on);
  }
  next->gpu=std::make_unique<AmdGpu::Liverpool>();next->gpu->ReserveCopyBufferSpace();next->gpu->SetVoPort(&next->port);
  next->instance=std::make_unique<Vulkan::Instance>(next->window,0,false,false);
  {
   const auto physical=next->instance->GetPhysicalDevice();
   const auto props=physical.getProperties();
   const auto families=physical.getQueueFamilyProperties();
   const auto family=next->instance->GetGraphicsQueueFamilyIndex();
   const auto bits=families.at(family).timestampValidBits;
   std::fprintf(stderr,"T171_GPU_TIMING vendor=%u device=%u driver=%u queue=%u valid_bits=%u period_ns=%.9g supported=%u\n",
    props.vendorID,props.deviceID,props.driverVersion,family,bits,props.limits.timestampPeriod,
    bits && props.limits.timestampPeriod>0);
#if ME1_FASE0_DIAG
   char row[160];
   std::snprintf(row, sizeof(row), "FASE0_DEVICE timestampPeriod=%.9g timestampValidBits=%u\n",
                 props.limits.timestampPeriod, bits);
   next->fase0_log += row;
#endif
  }
  next->scheduler=std::make_unique<Vulkan::Scheduler>(*next->instance);
  // Swapchain requires only Instance + Window, not Rasterizer/PipelineCache.
  next->swapchain=std::make_unique<Vulkan::Swapchain>(*next->instance,next->window);
#ifdef __SWITCH__
  next->startup_hud=std::make_unique<HudStaging>(*next->instance,true);
  require(next->startup_hud->mapped,"startup staging allocation failed");
  {
   T791::Observe observe(startup_progress,next.get());
   next->rasterizer=std::make_unique<Vulkan::Rasterizer>(*next->instance,*next->scheduler,next->gpu.get());
  VA1354::Dump("startup/resources");
  }
  if(next->startup_error)std::rethrow_exception(next->startup_error);
  require(next->startup_final,"cache preparation did not present a final result");
#else
  next->rasterizer=std::make_unique<Vulkan::Rasterizer>(*next->instance,*next->scheduler,next->gpu.get());
  VA1354::Dump("startup/resources");
#endif
#ifdef __SWITCH__
  next->rasterizer->MapMemory(Core::MemoryManager::ManagedMinimum,guest_size-Core::MemoryManager::ManagedMinimum);
#endif
  next->gpu->SubmitGfx(Libraries::GnmDriver::InitSequence350,{});next->drain();
  context=std::move(next);
  T2736::Arm();
  try{start_cache_writer(*context);}catch(const std::exception& error){log_error("vkpc_worker",error.what());}
#ifdef __SWITCH__
  invalidations.Open(Core::MemoryManager::ManagedMinimum,guest_size);
#else
  invalidations.Open(0,UINT64_MAX);
#endif
  T8::Profile::snapshots.Reset();
  if(lift_capture_ppm_prepare)lift_capture_ppm_prepare();
  last_flip_ns=0;std::fprintf(stderr,"T8B_INIT arena_backing=%zu bounded_async=1 InitSequence350=complete\n",guest_size);return 0;
 }catch(const std::exception& error){clear_arena();log_error("init",error.what());return -EIO;}
}
extern "C" int lift_vc_register_buffers(uint32_t start,uint32_t count,const uint64_t* addresses,const LiftVcBufferAttr* attr){
 if(!count || !addresses || !attr || start>=Libraries::VideoOut::MaxDisplayBuffers || count>Libraries::VideoOut::MaxDisplayBuffers-start || !attr->width || !attr->height || attr->pitch<attr->width)return -EINVAL;
 return invoke("register_buffers",ApiSite::RegisterBuffers,[&]{auto& c=active();std::vector<Registration> pending;pending.reserve(count);
  for(u32 i=0;i<count;++i){Registration r{};r.address=addresses[i];r.group.is_occupied=true;
   r.group.attrib.pixel_format=Libraries::VideoOut::PixelFormat(attr->pixel_format);r.group.attrib.tiling_mode=Libraries::VideoOut::TilingMode(attr->tiling_mode);
   r.group.attrib.width=attr->width;r.group.attrib.height=attr->height;r.group.attrib.pitch_in_pixel=attr->pitch;
   (void)videoout_format(r.group.attrib.pixel_format);
   VideoCore::TextureCache::ImageDesc desc(r.group,r.address);require(range(r.address,desc.info.guest_size),"registered image outside arena backing");pending.push_back(r);}
  for(u32 i=0;i<count;++i)c.buffers[start+i]=pending[i];
 });
}
#endif // T8B_SUBMIT_TEST: the real entry point below is shared with the host fixture.
#include "lift_g3_trace.h"
#if ME1_ORBIS_RHI_B1_SHADOW
extern "C" void me1_orbis_b1_register_dcb_guest(const void* host_words, uint64_t guest_addr);
namespace {
struct B1CaptureCtx {
    LiftVcCapture fn;
    void* opaque;
};
thread_local B1CaptureCtx g_b1_capture_ctx{};
int b1_capture_wrapper(void* /*unused*/, LiftVcSpan* dcbs, uint32_t nd, LiftVcSpan* ccbs, uint32_t nc, void** owner) {
    const auto ctx = g_b1_capture_ctx;
    if (ctx.fn == T2004::CaptureCopy) {
        for (uint32_t i = 0; i < nd; ++i) {
            if (reinterpret_cast<uintptr_t>(dcbs[i].words) & 3) {
                return -1;
            }
        }
    }
    const int res = ctx.fn(ctx.opaque, dcbs, nd, ccbs, nc, owner);
    if (res == 0 && owner && *owner) {
        for (uint32_t i = 0; i < nd; ++i) {
            me1_orbis_b1_register_dcb_guest(dcbs[i].words, dcbs[i].guest_addr);
        }
    }
    return res;
}
} // namespace
#endif
extern "C" int lift_vc_submit_gfx_capture(const LiftVcSpan* dcbs,uint32_t nd,const LiftVcSpan* ccbs,uint32_t nc,
                                             LiftVcCapture capture,LiftVcRelease release,void* opaque){
 return invoke("submit_gfx",ApiSite::SubmitGfx,[&]{
  auto& c=active();
#ifndef T8B_SUBMIT_TEST
#if defined(LIFT_EARLYFLIP_C2) && LIFT_EARLYFLIP_C2
  if(lift_c2_early_flip_active && lift_c2_early_flip_active())queue_invalidations(c);
  else apply_invalidations(c);
#else
  apply_invalidations(c);
#endif
#endif
  c.cache_boundary=false;
#if ME1_ORBIS_RHI_B1_SHADOW
  g_b1_capture_ctx = {capture, opaque};
  c.pending.Enqueue(*c.gpu,c.faulted,dcbs,nd,ccbs,nc,b1_capture_wrapper,release,nullptr,range);
#else
  c.pending.Enqueue(*c.gpu,c.faulted,dcbs,nd,ccbs,nc,capture,release,opaque,range);
#endif
#if ME1_G3_TRACE
  if (lift_g3_copy && lift_g3_ticket)
      G3(GEN, lift_g3_ticket, c.pending.Generation(), lift_g3_copy, 0, 0);
#endif
#ifdef T413_REPLAY_TEST
  if(std::getenv("T413_REPLAY_DRAIN")){c.wait_pending();c.rasterizer->Finish();}
#endif
 });
}
extern "C" int lift_vc_submit_gfx(const LiftVcSpan* dcbs,uint32_t nd,const LiftVcSpan* ccbs,uint32_t nc){
 return lift_vc_submit_gfx_capture(dcbs,nd,ccbs,nc,T2004::CaptureCopy,T2004::ReleaseCopy,nullptr);
}
/* T4098: lock-free watermark read from the guest thread (vo_flip admission). It
 * only touches the queue's atomic counter, never `context` or api_mutex, so it is
 * safe while the renderer is busy. */
extern "C" uint64_t lift_vc_presentation_generation(void){
 return T2004::Queue<AmdGpu::Liverpool>::Generation();
}
#ifndef T8B_SUBMIT_TEST
static std::mutex presentation_mutex;
static uint64_t presentation_sequence=0,presentation_host_sequence=0;
#if defined(LIFT_PRESENT_TRACE) && LIFT_PRESENT_TRACE
static std::atomic<uint32_t> g_vc_present_phase{0};
static std::atomic<uint64_t> g_vc_present_ticket{0};
extern "C" void lift_vc_present_trace_state(uint32_t* phase,uint64_t* ticket,uint64_t* cp_gen){
 if(phase)*phase=g_vc_present_phase.load(std::memory_order_relaxed);
 if(ticket)*ticket=g_vc_present_ticket.load(std::memory_order_relaxed);
 if(cp_gen)*cp_gen=T2004::Queue<AmdGpu::Liverpool>::Generation();
}
#endif
extern "C" int lift_vc_present(uint32_t index,uint64_t flip_arg){
 return lift_vc_present_at(index,flip_arg,UINT64_MAX);
}
#ifdef ME1_TUNE_MENU
extern "C" void me1_tune_get_frame_resolution(uint32_t* rt_w, uint32_t* rt_h, uint32_t* vp_w, uint32_t* vp_h);
extern "C" void me1_tune_set_frame_resolution(uint32_t rt_w, uint32_t rt_h, uint32_t vp_w, uint32_t vp_h);
extern "C" void me1_tune_present_tick(uint64_t pub_seq, double now_s, double ms, double draws,
                                      double cpu_main_ms, double cpu_cp_ms, double gpu_ms);
#endif

#if defined(LIFT_EARLYFLIP_C2) && LIFT_EARLYFLIP_C2
static std::atomic<Vulkan::Scheduler*> g_c2_scheduler{nullptr};
static std::atomic<uint64_t> g_c2_last_present_tick{0};
static std::atomic<uint32_t> g_c2_worker_phase{0};
static std::atomic<uint64_t> g_c2_worker_ticket_seq{0};
static std::atomic<uint32_t> g_c2_in_task{0};
static std::atomic<uint32_t> g_c2_task_phase{0};
extern "C" void lift_c2_backend_diag_snapshot(uint32_t* w_phase, uint64_t* w_tseq, uint32_t* in_task, uint32_t* task_phase){
 if(w_phase)*w_phase=g_c2_worker_phase.load(std::memory_order_acquire);
 if(w_tseq)*w_tseq=g_c2_worker_ticket_seq.load(std::memory_order_acquire);
 if(in_task)*in_task=g_c2_in_task.load(std::memory_order_acquire);
 if(task_phase)*task_phase=g_c2_task_phase.load(std::memory_order_acquire);
}
extern "C" void lift_vc_c2_wait_present_tick(void){
 const uint64_t tick=g_c2_last_present_tick.exchange(0,std::memory_order_acq_rel);
 Vulkan::Scheduler* sched=g_c2_scheduler.load(std::memory_order_acquire);
 if(tick && sched){sched->Wait(tick);}
}
#endif

extern "C" uint64_t lift_vc_enqueue_present_fifo(uint32_t index,uint64_t wait_generation){
#if defined(LIFT_EARLYFLIP_C2) && LIFT_EARLYFLIP_C2
 if(wait_generation==UINT64_MAX)return 0;
 ApiLock lock(api_mutex,ApiSite::EnqueuePresent);
 if(!context)return 0;
 auto& c=*context;
 if(index>=c.buffers.size() || !c.buffers[index].has_value())return 0;
 const Registration r=*c.buffers[index];
 auto item=std::make_shared<Context::C2FifoPresent>();
 {
  std::scoped_lock lk(c.c2_mutex);
  item->seq=c.c2_next_seq++;
  c.c2_fifo_queue.push_back(item);
 }
 item->cp_ticket=c.gpu->SubmitFifoTask([&c,item,r](){
  g_c2_in_task.store(1,std::memory_order_release);
  g_c2_task_phase.store(1,std::memory_order_release);
  const uint64_t t0=T8::Profile::Now();
  try{
   static bool menu_witness=false;if(!menu_witness){menu_witness=true;lift_capture_observe_phase(0,T8::FpsHud::State::NowNs());}
   const size_t slot=c.presents.Slot();
   item->slot=slot;
   c.presents.Acquire([&](u64 tick){c.scheduler->Wait(tick);});
   g_c2_task_phase.store(2,std::memory_order_release);
   c.ppm_staging[slot].harvest(&c.tune_native_ppm_saved,&c.tune_native_ppm_in_flight);
   apply_invalidations(c);
   VideoCore::TextureCache::ImageDesc desc(r.group,r.address);
   auto& cache=c.rasterizer->GetTextureCache();
   auto id=cache.FindImage(desc);
   cache.UpdateImage(id);
   auto& image=cache.GetImage(id);
   auto& out=prepare_output(c,image,videoout_format(r.group.attrib.pixel_format),slot);
   auto& scheduler=*c.scheduler;
#ifdef T8_DRAW_PIPE
   c.rasterizer->DrainDrawPipe(Vulkan::DrawPipe::ReasonSubmissionEnd);
#endif
   auto& scanner=c.rasterizer->GetDirtyScanner();
   item->dc=scanner.TakeFlipCounters();
   scanner.AdvanceFrame();
   item->draws=t8_take_draw_count?t8_take_draw_count():0;
   {
    const uint64_t wait_t0=T8::Profile::Now();
    uint64_t drains=0;
    g_c2_task_phase.store(3,std::memory_order_release);
    std::unique_lock lk(c.c2_mutex);
    while(c.c2_worker_presented_seq+1<item->seq){
     if(c.c2_cv.wait_for(lk,std::chrono::microseconds(200),[&]{return c.c2_worker_presented_seq+1>=item->seq;}))break;
     lk.unlock();
     c.gpu->DrainCommands();
     ++drains;
     lk.lock();
    }
    item->drain_cmds=drains;
    item->c2_wait_us=(T8::Profile::Now()-wait_t0)/1000;
   }
   auto& swapchain=*c.swapchain;
   g_c2_task_phase.store(4,std::memory_order_release);
   require(swapchain.AcquireNextImage(),"swapchain acquisition failed");
   LiftCapturePpmRequest ppm_req{};
   bool record_ppm=false;
   bool capture_swapchain_with_menu=true;
   bool want_tune_native=false;
#ifdef ME1_TUNE_MENU
   want_tune_native=tune_menu_bridge_show_flag_active() && tune_menu_bridge_is_open() && !c.tune_native_ppm_saved && !c.tune_native_ppm_in_flight;
#endif
   const auto dst=swapchain.GetExtent();
   const unsigned cap_w=capture_swapchain_with_menu?dst.width:out.width;
   const unsigned cap_h=capture_swapchain_with_menu?dst.height:out.height;
   const vk::Format cap_fmt=capture_swapchain_with_menu?swapchain.GetSurfaceFormat().format:out.format;
   if((lift_capture_ppm_peek || want_tune_native) && cap_w && cap_h && cap_w<=8192 && cap_h<=8192){
    const uint64_t now_ns=T8::FpsHud::State::NowNs();
    const uint64_t mark_ns=lift_capture_reserved_id?lift_capture_reserved_id():0;
    const unsigned phase=lift_capture_phase?lift_capture_phase():0;
    unsigned fmt_kind=LIFT_PPM_FMT_RGBA8;
    bool fmt_ok=true;
    if(cap_fmt==vk::Format::eB8G8R8A8Srgb || cap_fmt==vk::Format::eB8G8R8A8Unorm)fmt_kind=LIFT_PPM_FMT_BGRA8;
    else if(cap_fmt==vk::Format::eR8G8B8A8Srgb || cap_fmt==vk::Format::eR8G8B8A8Unorm)fmt_kind=LIFT_PPM_FMT_RGBA8;
    else if(cap_fmt==vk::Format::eA2R10G10B10UnormPack32)fmt_kind=LIFT_PPM_FMT_A2R10G10B10;
    else fmt_ok=false;
    const size_t bytes=size_t(cap_w)*cap_h*4;
    const bool want_tramo=fmt_ok && lift_capture_ppm_peek && lift_capture_ppm_peek(now_ns,mark_ns,phase,&ppm_req);
    if(fmt_ok && (want_tramo || want_tune_native)){
     auto& ps=c.ppm_staging[slot];
     if(ps.ensure(*c.instance,bytes)){ps.width=cap_w;ps.height=cap_h;ps.fmt_kind=fmt_kind;ps.save_tramo=want_tramo;ps.save_tune_native=want_tune_native;record_ppm=true;}
    }
   }
   g_c2_task_phase.store(5,std::memory_order_release);
   scheduler.EndRendering();
   auto cmd=scheduler.CommandBuffer();
   const vk::ImageSubresourceRange range{vk::ImageAspectFlagBits::eColor,0,1,0,1};
   vk::ImageMemoryBarrier2 barrier{.srcStageMask=vk::PipelineStageFlagBits2::eNone,.dstStageMask=vk::PipelineStageFlagBits2::eTransfer,.dstAccessMask=vk::AccessFlagBits2::eTransferWrite,.oldLayout=vk::ImageLayout::eUndefined,.newLayout=vk::ImageLayout::eTransferDstOptimal,.image=swapchain.Image(),.subresourceRange=range};
   Blackbox116::Command(cmd).pipelineBarrier2(vk::DependencyInfo{.imageMemoryBarrierCount=1,.pImageMemoryBarriers=&barrier});
   vk::ImageBlit blit{};blit.srcSubresource={vk::ImageAspectFlagBits::eColor,0,0,1};blit.dstSubresource=blit.srcSubresource;blit.srcOffsets[1]=vk::Offset3D{int(out.width),int(out.height),1};blit.dstOffsets[1]=vk::Offset3D{int(dst.width),int(dst.height),1};
   Blackbox116::Command(cmd).blitImage(vk::Image(out.image),vk::ImageLayout::eTransferSrcOptimal,swapchain.Image(),vk::ImageLayout::eTransferDstOptimal,blit,vk::Filter::eLinear);
   if(record_ppm && !capture_swapchain_with_menu){
    auto& ps=c.ppm_staging[slot];
    const size_t bytes=size_t(ps.width)*ps.height*4;
    vk::BufferImageCopy copy{.imageSubresource={vk::ImageAspectFlagBits::eColor,0,0,1},.imageExtent={ps.width,ps.height,1}};
    Blackbox116::Command(cmd).copyImageToBuffer(vk::Image(out.image),vk::ImageLayout::eTransferSrcOptimal,vk::Buffer(ps.buffer),copy);
    vk::BufferMemoryBarrier2 host_barrier{.srcStageMask=vk::PipelineStageFlagBits2::eTransfer,.srcAccessMask=vk::AccessFlagBits2::eTransferWrite,.dstStageMask=vk::PipelineStageFlagBits2::eHost,.dstAccessMask=vk::AccessFlagBits2::eHostRead,.buffer=vk::Buffer(ps.buffer),.offset=0,.size=bytes};
    Blackbox116::Command(cmd).pipelineBarrier2(vk::DependencyInfo{.bufferMemoryBarrierCount=1,.pBufferMemoryBarriers=&host_barrier});
   }
   auto& hud=c.hud_slots[slot];
   if(!hud)hud=std::make_unique<HudStaging>(*c.instance);
   hud->record(cmd,swapchain.Image(),dst,swapchain.GetSurfaceFormat().format);
   if(record_ppm && capture_swapchain_with_menu){
    barrier.srcStageMask=vk::PipelineStageFlagBits2::eTransfer;barrier.srcAccessMask=vk::AccessFlagBits2::eTransferWrite;barrier.dstStageMask=vk::PipelineStageFlagBits2::eTransfer;barrier.dstAccessMask=vk::AccessFlagBits2::eTransferRead;barrier.oldLayout=vk::ImageLayout::eTransferDstOptimal;barrier.newLayout=vk::ImageLayout::eTransferSrcOptimal;
    Blackbox116::Command(cmd).pipelineBarrier2(vk::DependencyInfo{.imageMemoryBarrierCount=1,.pImageMemoryBarriers=&barrier});
    auto& ps=c.ppm_staging[slot];
    const size_t bytes=size_t(ps.width)*ps.height*4;
    vk::BufferImageCopy copy{.imageSubresource={vk::ImageAspectFlagBits::eColor,0,0,1},.imageExtent={ps.width,ps.height,1}};
    Blackbox116::Command(cmd).copyImageToBuffer(swapchain.Image(),vk::ImageLayout::eTransferSrcOptimal,vk::Buffer(ps.buffer),copy);
    vk::BufferMemoryBarrier2 host_barrier{.srcStageMask=vk::PipelineStageFlagBits2::eTransfer,.srcAccessMask=vk::AccessFlagBits2::eTransferWrite,.dstStageMask=vk::PipelineStageFlagBits2::eHost,.dstAccessMask=vk::AccessFlagBits2::eHostRead,.buffer=vk::Buffer(ps.buffer),.offset=0,.size=bytes};
    Blackbox116::Command(cmd).pipelineBarrier2(vk::DependencyInfo{.bufferMemoryBarrierCount=1,.pBufferMemoryBarriers=&host_barrier});
    barrier.srcStageMask=vk::PipelineStageFlagBits2::eTransfer;barrier.srcAccessMask=vk::AccessFlagBits2::eTransferRead;barrier.dstStageMask=vk::PipelineStageFlagBits2::eNone;barrier.dstAccessMask={};barrier.oldLayout=vk::ImageLayout::eTransferSrcOptimal;barrier.newLayout=vk::ImageLayout::ePresentSrcKHR;
    Blackbox116::Command(cmd).pipelineBarrier2(vk::DependencyInfo{.imageMemoryBarrierCount=1,.pImageMemoryBarriers=&barrier});
   }else{
    barrier.srcStageMask=vk::PipelineStageFlagBits2::eTransfer;barrier.srcAccessMask=vk::AccessFlagBits2::eTransferWrite;barrier.dstStageMask=vk::PipelineStageFlagBits2::eNone;barrier.dstAccessMask={};barrier.oldLayout=vk::ImageLayout::eTransferDstOptimal;barrier.newLayout=vk::ImageLayout::ePresentSrcKHR;
    Blackbox116::Command(cmd).pipelineBarrier2(vk::DependencyInfo{.imageMemoryBarrierCount=1,.pImageMemoryBarriers=&barrier});
   }
   Vulkan::SubmitInfo submit{};
   submit.AddWait(swapchain.GetImageAcquiredSemaphore(),0);
   submit.AddSignal(swapchain.GetPresentReadySemaphore(),0);
   const u64 submit_tick=scheduler.CurrentTick();
   g_c2_task_phase.store(6,std::memory_order_release);
   scheduler.Flush(submit);
   c.presents.Submitted(submit_tick);
   g_c2_scheduler.store(&scheduler,std::memory_order_release);
   g_c2_last_present_tick.store(submit_tick,std::memory_order_release);
   if(record_ppm){
    c.ppm_staging[slot].req=ppm_req;
    c.ppm_staging[slot].pending=true;
    if(c.ppm_staging[slot].save_tramo && lift_capture_ppm_commit_request)lift_capture_ppm_commit_request(&ppm_req);
    if(c.ppm_staging[slot].save_tune_native)c.tune_native_ppm_in_flight=true;
   }
   if(t488_present_requires_finish(swapchain.GetImageCount(),T8::Diag::Get(T8_DIAG_EOP)==T8_EOP_FINISH)){T8::Profile::FinishScope site{T8::Profile::FinishSite::Present};scheduler.Finish();c.presents.Drained();g_c2_last_present_tick.store(0,std::memory_order_release);}
   c.presents.Presented();
   PublishHudPass();
   T633::Flush();
#ifdef __SWITCH__
   T487::FrameBoundary(scheduler,*c.instance);
#endif
   item->ok=true;
  }catch(const std::exception& e){
   item->error=e.what();
   char fline[256];
   std::snprintf(fline,sizeof(fline),"C2_PRESENT_FAIL where=c2_fifo err=%s",item->error.c_str());
   if(lift_session_log_line)lift_session_log_line(fline);
  }catch(...){
   item->error="C2 FIFO present failed";
   if(lift_session_log_line)lift_session_log_line("C2_PRESENT_FAIL where=c2_fifo err=unknown");
  }
  item->cp_ns=T8::Profile::Now()-t0;
  g_c2_task_phase.store(0,std::memory_order_release);
  g_c2_in_task.store(0,std::memory_order_release);
  item->done.release();
 });
 return item->seq;
#else
 (void)index; (void)wait_generation;
 return 0;
#endif
}

extern "C" int lift_vc_present_at(uint32_t index,uint64_t flip_arg,uint64_t wait_generation){
#if defined(LIFT_EARLYFLIP_C2) && LIFT_EARLYFLIP_C2
 struct C2WorkerPhaseReset {
  ~C2WorkerPhaseReset(){
   g_c2_worker_phase.store(0,std::memory_order_release);
   g_c2_worker_ticket_seq.store(0,std::memory_order_release);
  }
 } c2_worker_reset;
 g_c2_worker_ticket_seq.store(0,std::memory_order_release);
 g_c2_worker_phase.store(1,std::memory_order_release);
#endif
#if defined(LIFT_PRESENT_TRACE) && LIFT_PRESENT_TRACE
 g_vc_present_ticket.store(0,std::memory_order_relaxed);
 g_vc_present_phase.store(1,std::memory_order_relaxed);
#endif
#if ME1_FASE0_DIAG
 std::string fase0_log;
 uint64_t fase0_pub = 0;
 std::unique_lock serial(presentation_mutex);
#elif defined(ME1_F1_SH_GEN_VERIFY)
 std::unique_lock serial(presentation_mutex);
#else
 std::lock_guard serial(presentation_mutex);
#endif
 const uint64_t sequence=++presentation_sequence;
 me2_pres_crumb(sequence, "ME2_PRES enter");
 bool image_presented=false;
 auto measurement=T3059::Begin(T8::Profile::Now);measurement.stage=1;
 LiftVcProfile delta{};
 lift_joint_present_begin(measurement.generation,measurement.frame);
 int present_result=0;
 {
  char message[256]{};
  try {
   std::vector<uint64_t> tickets;
   AmdGpu::Liverpool* gpu=nullptr;
   std::optional<ApiLock> lock(std::in_place,api_mutex,ApiSite::Present);
   lift_async_present_handoff();
   {
    auto& c=active();
    if(lift_r0v3_poll_capture)lift_r0v3_poll_capture();
#if defined(LIFT_EARLYFLIP_C2) && LIFT_EARLYFLIP_C2
    if(wait_generation==UINT64_MAX)apply_invalidations(c);
#else
    apply_invalidations(c);
#endif
    require(index<c.buffers.size() && c.buffers[index].has_value(),"unregistered present index");
    c.pending.Retire(*c.gpu);
    /* T4098: wait only the FIFO prefix published at or before this flip's
     * admission. UINT64_MAX preserves the previous "all pending" behaviour. */
    tickets=c.pending.PendingTicketsThrough(wait_generation);
    for(uint64_t ticket:tickets){
     if(!ticket)throw std::runtime_error("CP ticket did not complete; retain command owners");
    }
    gpu=c.gpu.get();
   }
   measurement.stage=2;
   me2_pres_crumb(sequence, tickets.empty() ? "ME2_PRES tickets_empty" : "ME2_PRES tickets_wait_begin");
   if(!tickets.empty()){
    lock.reset();
    for(uint64_t ticket:tickets){
     lift_joint_wait(ticket);
#if defined(LIFT_EARLYFLIP_C2) && LIFT_EARLYFLIP_C2
     g_c2_worker_ticket_seq.store(ticket,std::memory_order_release);
     g_c2_worker_phase.store(2,std::memory_order_release);
#endif
#if defined(LIFT_PRESENT_TRACE) && LIFT_PRESENT_TRACE
     g_vc_present_ticket.store(ticket,std::memory_order_relaxed);
     g_vc_present_phase.store(2,std::memory_order_relaxed);
#endif
     if(!measurement.WaitTicket(ticket,[&]{return gpu->WaitSubmitTicket(ticket);})){
      throw std::runtime_error("CP ticket did not complete; retain command owners");
     }
    }
#if defined(LIFT_PRESENT_TRACE) && LIFT_PRESENT_TRACE
    g_vc_present_phase.store(3,std::memory_order_relaxed);
    g_vc_present_ticket.store(0,std::memory_order_relaxed);
#endif
#if defined(LIFT_EARLYFLIP_C2) && LIFT_EARLYFLIP_C2
    g_c2_worker_phase.store(3,std::memory_order_release);
    g_c2_worker_ticket_seq.store(0,std::memory_order_release);
#endif
    lock.emplace(api_mutex, ApiSite::Present);
   }
   me2_pres_crumb(sequence, "ME2_PRES after_wait_tickets");
   auto& c=active();
   c.pending.Retire(*c.gpu);
   /* T4098: every batch published before this flip carries gen<=wait_generation and
    * was waited above; later submits carry a higher generation, so this cheap check
    * closes the old api_mutex window (600-609) without rescanning at wake-up. Skip
    * it on the UINT64_MAX sentinel: there it keeps today's semantics by design. */
   require(wait_generation==UINT64_MAX || !c.pending.HasTicketsThrough(wait_generation),
           "CP batch published before this flip did not complete");
#if defined(LIFT_EARLYFLIP_C2) && LIFT_EARLYFLIP_C2
   if(wait_generation==UINT64_MAX)apply_invalidations(c);
#else
   apply_invalidations(c);
#endif
   require(index<c.buffers.size() && c.buffers[index].has_value(),"unregistered present index");
   if(lift_async_present_complete_flip)lift_async_present_complete_flip();
#if defined(LIFT_PRESENT_TRACE) && LIFT_PRESENT_TRACE
   g_vc_present_phase.store(4,std::memory_order_relaxed);
#endif
#if defined(LIFT_EARLYFLIP_C2) && LIFT_EARLYFLIP_C2
   g_c2_worker_phase.store(4,std::memory_order_release);
#endif
#if defined(LIFT_EARLYFLIP_SKIP_WGI) && LIFT_EARLYFLIP_SKIP_WGI
   if(wait_generation==UINT64_MAX){
    measurement.WaitGpu([&]{c.gpu->WaitGpuIdle();});
   }
#else
   measurement.WaitGpu([&]{c.gpu->WaitGpuIdle();});
#endif
#if defined(LIFT_PRESENT_TRACE) && LIFT_PRESENT_TRACE
   g_vc_present_phase.store(5,std::memory_order_relaxed);
#endif
   c.pending.Retire(*c.gpu);
   me2_pres_crumb(sequence, "ME2_PRES after_wait_gpu");
   measurement.stage=4;
   VideoCore::DirtyScanner::Counters dc{};
#ifdef ME1_TUNE_MENU
   uint64_t t4660_frame_draws=0;
#endif
#if defined(LIFT_EARLYFLIP_C2) && LIFT_EARLYFLIP_C2
   std::shared_ptr<Context::C2FifoPresent> c2_item;
   if(wait_generation!=UINT64_MAX){
    std::scoped_lock lk(c.c2_mutex);
    if(!c.c2_fifo_queue.empty()){
     c2_item=c.c2_fifo_queue.front();
     c.c2_fifo_queue.pop_front();
    }
   }
   if(c2_item){
    struct C2SeqGuard {
     Context& ctx; uint64_t seq;
     ~C2SeqGuard(){
      std::scoped_lock lk(ctx.c2_mutex);
      ctx.c2_worker_presented_seq=std::max(ctx.c2_worker_presented_seq,seq);
      ctx.c2_cv.notify_all();
     }
    } c2_guard{c,c2_item->seq};
    const uint64_t w0=T8::Profile::Now();
    lock.reset();
    g_c2_worker_ticket_seq.store(c2_item->seq,std::memory_order_release);
    g_c2_worker_phase.store(5,std::memory_order_release);
    me2_pres_crumb(sequence, "ME2_PRES c2_wait_done");
    c2_item->done.acquire();
    me2_pres_crumb(sequence, "ME2_PRES c2_done_ok");
    g_c2_worker_phase.store(6,std::memory_order_release);
    const uint64_t wait_ns=T8::Profile::Now()-w0;
    if(!c2_item->ok){
     lock.emplace(api_mutex, ApiSite::Present);
     throw std::runtime_error(c2_item->error);
    }
    {
     std::scoped_lock slk{Vulkan::Scheduler::submit_mutex};
     me2_pres_crumb(sequence, "ME2_PRES swapchain_present_begin");
     const bool presented=c.swapchain->Present();
     me2_pres_crumb(sequence, presented ? "ME2_PRES swapchain_present_ok" : "ME2_PRES swapchain_present_fail");
     require(presented,"swapchain presentation failed");
     image_presented=true;
     ++presentation_host_sequence;
    }
    {
     std::scoped_lock lk(c.c2_mutex);
     c.c2_worker_presented_seq=std::max(c.c2_worker_presented_seq,c2_item->seq);
     c.c2_cv.notify_all();
    }
    lock.emplace(api_mutex, ApiSite::Present);
    if(c.hud_slots[c2_item->slot])c.hud_slots[c2_item->slot]->state.Presented(T8::FpsHud::State::NowNs());
    c.startup_hud.reset();
    dc=c2_item->dc;
    uint64_t inflight=0;
    {
     std::scoped_lock lk(c.c2_mutex);
     inflight=(c.c2_next_seq>1 && (c.c2_next_seq-1)>c2_item->seq)?((c.c2_next_seq-1)-c2_item->seq):0;
    }
    ++c.c2_stat_frames;
    c.c2_stat_cp_ns+=c2_item->cp_ns;
    c.c2_stat_worker_wait_ns+=wait_ns;
    c.c2_stat_draws+=c2_item->draws;
    c.c2_stat_inflight_sum+=inflight;
    if(inflight>c.c2_stat_inflight_max)c.c2_stat_inflight_max=inflight;
    c.c2_stat_drain_cmds+=c2_item->drain_cmds;
    c.c2_stat_c2_wait_us+=c2_item->c2_wait_us;
    if(c.c2_stat_frames>=60){
     const double f=static_cast<double>(c.c2_stat_frames);
     uint64_t vo_wait_ns=0,vo_wait_max_ns=0,tr_labels=0,vo_inf_max=0,fs_ns=0,fs_cnt=0;
     if(lift_c2_take_stats)lift_c2_take_stats(&vo_wait_ns,&vo_wait_max_ns,&tr_labels,&vo_inf_max,&fs_ns,&fs_cnt);
     const double vo_wait_avg_ms=(static_cast<double>(vo_wait_ns)/f)/1e6;
     const double vo_wait_max_ms=static_cast<double>(vo_wait_max_ns)/1e6;
     const double fs_avg_ms=fs_cnt?(static_cast<double>(fs_ns)/static_cast<double>(fs_cnt))/1e6:0.0;
     char c2line[512];
     std::snprintf(c2line,sizeof(c2line),
      "C2_STATS frames=%llu cp_avg_ms=%.3f wait_avg_ms=%.3f vo_wait_avg_ms=%.3f vo_wait_max_ms=%.3f tr_labels=%llu vo_inflight_max=%llu inflight_avg=%.2f inflight_max=%llu flip_submit_avg_ms=%.3f draws_avg=%.1f drain_cmds_avg=%.2f c2_wait_avg_us=%.1f",
      (unsigned long long)c.c2_stat_frames,
      (static_cast<double>(c.c2_stat_cp_ns)/f)/1e6,
      (static_cast<double>(c.c2_stat_worker_wait_ns)/f)/1e6,
      vo_wait_avg_ms,
      vo_wait_max_ms,
      (unsigned long long)tr_labels,
      (unsigned long long)vo_inf_max,
      static_cast<double>(c.c2_stat_inflight_sum)/f,
      (unsigned long long)c.c2_stat_inflight_max,
      fs_avg_ms,
      static_cast<double>(c.c2_stat_draws)/f,
      static_cast<double>(c.c2_stat_drain_cmds)/f,
      static_cast<double>(c.c2_stat_c2_wait_us)/f);
     if(lift_session_log_line)lift_session_log_line(c2line);
     if(lift_c2_take_t21_waits){
      uint64_t tw[LIFT_C2_T21_SITES]={};
      lift_c2_take_t21_waits(tw,LIFT_C2_T21_SITES);
#if defined(ME1_OCCL_WAKE) && ME1_OCCL_WAKE
      uint64_t occl_ev=0,occl_to=0;
      if(lift_c2_take_occl_wake_stats)lift_c2_take_occl_wake_stats(&occl_ev,&occl_to);
      std::snprintf(c2line,sizeof(c2line),
       "C2_T21 frames=%llu flip_prev_ms=%.3f flip_gpu_ms=%.3f equeue_ms=%.3f slice_ms=%.3f submit_ms=%.3f occl_wait_ms=%.3f occl_ev=%llu occl_to=%llu",
       (unsigned long long)f,tw[1]/f/1e6,tw[2]/f/1e6,tw[3]/f/1e6,tw[4]/f/1e6,tw[5]/f/1e6,tw[6]/f/1e6,
       (unsigned long long)occl_ev,(unsigned long long)occl_to);
#elif defined(ME1_OCCL_NO_WAIT) && ME1_OCCL_NO_WAIT
      uint64_t nw_hit=0,nw_vis=0,nw_occl=0,nw_no_hist=0,nw_fb_q0=0;
      if(lift_c2_take_occl_no_wait_stats)lift_c2_take_occl_no_wait_stats(&nw_hit,&nw_vis,&nw_occl,&nw_no_hist,&nw_fb_q0);
      uint64_t u_rip[5]={},u_calls[5]={},u_ns[5]={};
      uint32_t u_n=0;
      if(lift_c2_take_usleep_top)lift_c2_take_usleep_top(u_rip,u_calls,u_ns,5u,&u_n);
      int pos=std::snprintf(c2line,sizeof(c2line),
       "C2_T21 frames=%llu flip_prev_ms=%.3f flip_gpu_ms=%.3f equeue_ms=%.3f slice_ms=%.3f submit_ms=%.3f occl_wait_ms=%.3f hit=%.1f vis=%.1f occl=%.1f no_hist=%.1f fb_q0=%.1f",
       (unsigned long long)f,tw[1]/f/1e6,tw[2]/f/1e6,tw[3]/f/1e6,tw[4]/f/1e6,tw[5]/f/1e6,tw[6]/f/1e6,
       static_cast<double>(nw_hit)/f,static_cast<double>(nw_vis)/f,
       static_cast<double>(nw_occl)/f,static_cast<double>(nw_no_hist)/f,static_cast<double>(nw_fb_q0)/f);
      if(u_n>0 && pos>0 && static_cast<size_t>(pos)<sizeof(c2line)){
       int n2=std::snprintf(c2line+pos,sizeof(c2line)-static_cast<size_t>(pos)," usleep_top=");
       if(n2>0)pos+=n2;
       for(uint32_t i=0;i<u_n && pos>0 && static_cast<size_t>(pos)<sizeof(c2line);++i){
        n2=std::snprintf(c2line+pos,sizeof(c2line)-static_cast<size_t>(pos),"%s0x%llx:%.1f/%.3f",
         i?",":"",static_cast<unsigned long long>(u_rip[i]),
         static_cast<double>(u_calls[i])/f,static_cast<double>(u_ns[i])/f/1e6);
        if(n2>0)pos+=n2;
       }
      }
#else
      std::snprintf(c2line,sizeof(c2line),
       "C2_T21 frames=%llu flip_prev_ms=%.3f flip_gpu_ms=%.3f equeue_ms=%.3f slice_ms=%.3f submit_ms=%.3f occl_wait_ms=%.3f",
       (unsigned long long)f,tw[1]/f/1e6,tw[2]/f/1e6,tw[3]/f/1e6,tw[4]/f/1e6,tw[5]/f/1e6,tw[6]/f/1e6);
#endif
      if(lift_session_log_line)lift_session_log_line(c2line);
     }
#if defined(T8_OCCL_UPSTREAM) && T8_OCCL_UPSTREAM
     {
      const auto os=c.rasterizer->TakeOcclusionStats();
      std::snprintf(c2line,sizeof(c2line),
       "C2_OCCL frames=%llu issued=%llu published=%llu lost=%llu end_to_publish_avg_ms=%.3f end_to_publish_max_ms=%.3f",
       (unsigned long long)f,(unsigned long long)os.issued,(unsigned long long)os.published,(unsigned long long)os.lost,
       os.published?static_cast<double>(os.ns_end_to_publish_sum)/static_cast<double>(os.published)/1e6:0.0,
       static_cast<double>(os.ns_end_to_publish_max)/1e6);
      if(lift_session_log_line)lift_session_log_line(c2line);
     }
#endif
     c.c2_stat_frames=0;c.c2_stat_cp_ns=0;c.c2_stat_worker_wait_ns=0;
     c.c2_stat_draws=0;c.c2_stat_inflight_sum=0;c.c2_stat_inflight_max=0;
     c.c2_stat_drain_cmds=0;c.c2_stat_c2_wait_us=0;
    }
    T3077::Frame();
    T2736::Emit(RV_FRAME);
   }else{
#endif
   output_buffer(c,index,"present",true,&image_presented,&presentation_host_sequence);
  T3077::Frame();
  T2736::Emit(RV_FRAME);
  run_on_gpu(c,[&]{
#ifdef T8_DRAW_PIPE
   c.rasterizer->DrainDrawPipe(Vulkan::DrawPipe::ReasonSubmissionEnd);
#endif
   auto& scanner=c.rasterizer->GetDirtyScanner();dc=scanner.TakeFlipCounters();scanner.AdvanceFrame();
#ifdef ME1_CP_DIFF_BENCH
   if (g_cp_ab_armed.load(std::memory_order_acquire) && !g_cp_ab_done.load(std::memory_order_relaxed)) {
    if (g_cp_ab_capturing.load(std::memory_order_acquire)) {
     g_cp_ab_capturing.store(false, std::memory_order_release);
     me1_cp_ab_set_capture_a(0);
     me1_cp_ab_save_post_regs();
     c.scheduler->Finish();

     auto get_subres_layout = [&](const VideoCore::Image& img, uint32_t mip,
                                  uint32_t slice) -> vk::ImageLayout {
      const auto& sub = img.backing->subresource_states;
      vk::ImageLayout l = img.backing->state.layout;
      if (!sub.empty()) {
       const size_t idx = size_t(mip) * img.info.resources.layers + slice;
       if (idx < sub.size()) {
        l = sub[idx].layout;
       }
      }
      return (l == vk::ImageLayout::eUndefined) ? vk::ImageLayout::eColorAttachmentOptimal : l;
     };

     auto clear_rt = [&]() {
      uint32_t rt_image_id = 0, rt_mip = 0, rt_slice = 0;
      if (!me1_cp_ab_get_rt_target(&rt_image_id, &rt_mip, &rt_slice)) {
       return;
      }
      auto& cache = c.rasterizer->GetTextureCache();
      auto& image = cache.GetImage(VideoCore::ImageId{rt_image_id});
      auto& sched = *c.scheduler;
      sched.EndRendering();
      const vk::ImageLayout orig_layout = get_subres_layout(image, rt_mip, rt_slice);
      auto cmd = sched.CommandBuffer();
      image.Transit(vk::ImageLayout::eTransferDstOptimal,
                    vk::AccessFlagBits2::eTransferWrite, {}, cmd);
      const vk::ImageSubresourceRange range{vk::ImageAspectFlagBits::eColor, rt_mip, 1,
                                          rt_slice, 1};
      cmd.clearColorImage(image.GetImage(), vk::ImageLayout::eTransferDstOptimal,
                          vk::ClearColorValue(std::array<float, 4>{0.0f, 0.0f, 0.0f, 0.0f}), range);
      image.Transit(orig_layout,
                    vk::AccessFlagBits2::eMemoryRead | vk::AccessFlagBits2::eMemoryWrite, {}, cmd);
      sched.Finish();
     };

     // 1 warm-up A
     me1_cp_ab_reset_vb_cache();
     me1_cp_ab_replay_a();
     c.scheduler->Finish();

     // Capture B + record A hashes on clean replay_a (from cleared RT)
     clear_rt();
     me1_cp_ab_set_record_a_hashes(1);
     me1_cp_ab_set_capture_b(1);
     me1_cp_ab_reset_vb_cache();
     me1_cp_ab_replay_a();
     c.scheduler->Finish();
     me1_cp_ab_set_capture_b(0);
     me1_cp_ab_set_record_a_hashes(0);

     auto compute_rt_sha256 = [&](uint8_t out_sha[32]) -> bool {
      uint32_t rt_image_id = 0, rt_mip = 0, rt_slice = 0;
      if (!me1_cp_ab_get_rt_target(&rt_image_id, &rt_mip, &rt_slice)) {
       return false;
      }
      auto& cache = c.rasterizer->GetTextureCache();
      auto& image = cache.GetImage(VideoCore::ImageId{rt_image_id});
      if (image.info.num_samples != 1 || image.info.num_bits == 0) {
       return false;
      }
      const uint32_t w = std::max<uint32_t>(image.info.size.width >> rt_mip, 1u);
      const uint32_t h = std::max<uint32_t>(image.info.size.height >> rt_mip, 1u);
      const size_t bytes = (size_t(w) * size_t(h) * size_t(image.info.num_bits)) / 8;
      if (bytes == 0) {
       return false;
      }
      PpmStagingSlot st{};
      if (!st.ensure(*c.instance, bytes)) {
       c.scheduler->Finish();
       return false;
      }
      auto& sched = *c.scheduler;
      sched.EndRendering();
      const vk::ImageLayout orig_layout = get_subres_layout(image, rt_mip, rt_slice);
      auto cmd = sched.CommandBuffer();
      image.Transit(vk::ImageLayout::eTransferSrcOptimal,
                    vk::AccessFlagBits2::eTransferRead, {}, cmd);
      vk::BufferImageCopy copy{.imageSubresource={vk::ImageAspectFlagBits::eColor, rt_mip, rt_slice, 1},
                               .imageExtent={w, h, 1}};
      cmd.copyImageToBuffer(image.GetImage(), vk::ImageLayout::eTransferSrcOptimal,
                            vk::Buffer(st.buffer), copy);
      image.Transit(orig_layout,
                    vk::AccessFlagBits2::eMemoryRead | vk::AccessFlagBits2::eMemoryWrite, {}, cmd);
      vk::BufferMemoryBarrier2 host_barrier{
          .srcStageMask=vk::PipelineStageFlagBits2::eTransfer,
          .srcAccessMask=vk::AccessFlagBits2::eTransferWrite,
          .dstStageMask=vk::PipelineStageFlagBits2::eHost,
          .dstAccessMask=vk::AccessFlagBits2::eHostRead,
          .buffer=vk::Buffer(st.buffer),
          .offset=0,
          .size=bytes};
      cmd.pipelineBarrier2(vk::DependencyInfo{.bufferMemoryBarrierCount=1,
                                              .pBufferMemoryBarriers=&host_barrier});
      sched.Finish();
      if (vmaInvalidateAllocation(st.allocator, st.allocation, 0, bytes) != VK_SUCCESS) {
       st.reset();
       return false;
      }
#ifdef __SWITCH__
      Sha256Context sctx;
      sha256ContextCreate(&sctx);
      sha256ContextUpdate(&sctx, st.mapped, bytes);
      sha256ContextGetHash(&sctx, out_sha);
#else
      std::memset(out_sha, 0, 32);
#endif
      st.reset();
      return true;
     };

     uint8_t sha_a[32]{};
     const bool rt_a_ok = compute_rt_sha256(sha_a);

     clear_rt();
     uint8_t sha_zero[32]{};
     const bool rt_zero_ok = compute_rt_sha256(sha_zero);

     // Validate B (clear RT first so B never inherits A's pixels + hash/RT check)
     clear_rt();
     me1_cp_ab_replay_b(1);
     c.scheduler->Finish();
     uint8_t sha_b[32]{};
     const bool rt_b_ok = compute_rt_sha256(sha_b);

     clear_rt();
     me1_cp_ab_replay_a();
     c.scheduler->Finish();
     uint8_t sha_a2[32]{};
     const bool rt_a2_ok = compute_rt_sha256(sha_a2);
     const int det_a = (rt_a_ok && rt_a2_ok && std::memcmp(sha_a, sha_a2, 32) == 0) ? 1 : 0;
     const int hashes_ok = me1_cp_ab_compare_hashes();
     const int rt_read_ok = (rt_a_ok && rt_b_ok) ? 1 : 0;
     const int rt_nonzero = (rt_a_ok && rt_zero_ok && std::memcmp(sha_a, sha_zero, 32) != 0) ? 1 : 0;
     const int rt_eq = (rt_read_ok && std::memcmp(sha_a, sha_b, 32) == 0) ? 1 : 0;
     const int rt_ok = (rt_eq && rt_nonzero) ? 1 : 0;
     const int valido_B = (hashes_ok && rt_ok) ? 1 : 0;

     // Flush empty cmdbuf to collect any pending timestamp before ABBA timing
     c.scheduler->Flush();

     // 4 ABBA pairs (AB, BA, AB, BA), separating recording vs Finish
     uint64_t total_a_rec_ns = 0;
     uint64_t total_a_fin_ns = 0;
     uint64_t total_b_rec_ns = 0;
     uint64_t total_b_fin_ns = 0;
     uint64_t total_a_submits = 0;
     uint64_t total_b_submits = 0;
     uint64_t total_a_gpu_ns = 0;
     uint64_t total_b_gpu_ns = 0;
     for (int p = 0; p < 4; ++p) {
      const bool a_first = ((p & 1) == 0);
      for (int pass = 0; pass < 2; ++pass) {
       const bool run_a = (pass == 0) ? a_first : !a_first;
       if (run_a) {
        me1_cp_ab_reset_vb_cache();
        const uint64_t s0 = T8::Profile::submits.load(std::memory_order_relaxed);
        const uint64_t g0 = T8::Profile::gpu_ns.load(std::memory_order_relaxed);
        const uint64_t t0 = T8::Profile::Now();
        me1_cp_ab_replay_a();
        const uint64_t t1 = T8::Profile::Now();
        c.scheduler->Finish();
        const uint64_t t2 = T8::Profile::Now();
        const uint64_t s1 = T8::Profile::submits.load(std::memory_order_relaxed);
        c.scheduler->Flush();
        const uint64_t g1 = T8::Profile::gpu_ns.load(std::memory_order_relaxed);
        total_a_rec_ns += (t1 - t0);
        total_a_fin_ns += (t2 - t1);
        total_a_submits += (s1 >= s0 ? s1 - s0 : 0);
        total_a_gpu_ns += (g1 >= g0 ? g1 - g0 : 0);
       } else {
        const uint64_t s0 = T8::Profile::submits.load(std::memory_order_relaxed);
        const uint64_t g0 = T8::Profile::gpu_ns.load(std::memory_order_relaxed);
        const uint64_t t0 = T8::Profile::Now();
        me1_cp_ab_replay_b(0);
        const uint64_t t1 = T8::Profile::Now();
        c.scheduler->Finish();
        const uint64_t t2 = T8::Profile::Now();
        const uint64_t s1 = T8::Profile::submits.load(std::memory_order_relaxed);
        c.scheduler->Flush();
        const uint64_t g1 = T8::Profile::gpu_ns.load(std::memory_order_relaxed);
        total_b_rec_ns += (t1 - t0);
        total_b_fin_ns += (t2 - t1);
        total_b_submits += (s1 >= s0 ? s1 - s0 : 0);
        total_b_gpu_ns += (g1 >= g0 ? g1 - g0 : 0);
       }
      }
     }

     // Negative tests outside timing: (1) mutate arg in B, (2) omit visible draw / dispatch in B
     me1_cp_ab_replay_b_ex(1, 1);
     c.scheduler->Finish();
     const int neg_hash_ok = (me1_cp_ab_compare_hashes() == 0) ? 1 : 0;

     clear_rt();
     me1_cp_ab_replay_b_ex(1, 2);
     c.scheduler->Finish();
     uint8_t sha_neg[32]{};
     bool rt_neg_ok = compute_rt_sha256(sha_neg);
     if (rt_a_ok && rt_neg_ok && std::memcmp(sha_a, sha_neg, 32) == 0) {
      clear_rt();
      me1_cp_ab_replay_b_ex(1, 3);
      c.scheduler->Finish();
      rt_neg_ok = compute_rt_sha256(sha_neg);
     }
     uint32_t neg_omitted_draws = 0;
     uint32_t neg_omitted_disp = 0;
     me1_cp_ab_get_neg_omitted(&neg_omitted_draws, &neg_omitted_disp);
     const int neg_sha_ok = (rt_a_ok && rt_zero_ok && rt_neg_ok &&
                             std::memcmp(sha_a, sha_zero, 32) != 0 &&
                             std::memcmp(sha_a, sha_neg, 32) != 0) ? 1 : 0;

     // Separate tracking overhead measurement
     uint64_t total_track_ns = 0;
     for (int k = 0; k < 4; ++k) {
      const uint64_t t0 = T8::Profile::Now();
      volatile uint64_t h = me1_cp_ab_hash_submits();
      (void)h;
      uint64_t ug = 0, rm = 0, te = 0, rg = 0;
      me1_cp_ab_get_inval_counters(&ug, &rm, &te, &rg);
      me1_cp_ab_run_dirty_scanner_tick();
      const uint64_t t1 = T8::Profile::Now();
      total_track_ns += (t1 - t0);
     }

     me1_cp_ab_restore_post_regs();
     g_cp_ab_done.store(true, std::memory_order_release);
     g_cp_ab_armed.store(false, std::memory_order_release);

     const uint32_t draws = me1_cp_ab_get_draw_count();
     const double t_A_ms = (double(total_a_rec_ns) / 4.0) / 1e6;
     const double t_B_ms = (double(total_b_rec_ns) / 4.0) / 1e6;
     const double dAB_ms = t_A_ms - t_B_ms;
     const double t_A_fin_ms = (double(total_a_fin_ns) / 4.0) / 1e6;
     const double t_B_fin_ms = (double(total_b_fin_ns) / 4.0) / 1e6;
     const double flushes_A = double(total_a_submits) / 4.0;
     const double flushes_B = double(total_b_submits) / 4.0;
     const double gpu_A_ms = (double(total_a_gpu_ns) / 4.0) / 1e6;
     const double gpu_B_ms = (double(total_b_gpu_ns) / 4.0) / 1e6;
     const double t_track_ms = (double(total_track_ns) / 4.0) / 1e6;
     const double dNeto_AB_ms = dAB_ms - t_track_ms;
     char cp_line[1024];
     const int cp_n = std::snprintf(
         cp_line, sizeof(cp_line),
         "[CP_AB_BENCH] draws=%u t_A_ms=%.3f t_B_ms=%.3f dAB_ms=%.3f "
         "t_A_fin_ms=%.3f t_B_fin_ms=%.3f flushes_A=%.1f flushes_B=%.1f "
         "gpu_A_ms=%.3f gpu_B_ms=%.3f t_track_ms=%.3f dNeto_AB_ms=%.3f "
         "valido_B=%d neg_hash_ok=%d neg_sha_ok=%d "
         "rt_read_ok=%d rt_nonzero=%d rt_eq=%d rt_zero_ok=%d rt_neg_ok=%d "
         "sha_a=%02x%02x%02x%02x sha_b=%02x%02x%02x%02x "
         "sha_neg=%02x%02x%02x%02x sha_zero=%02x%02x%02x%02x "
         "sha_a2=%02x%02x%02x%02x det_a=%d "
         "neg_omitted_draws=%u neg_omitted_disp=%u\n",
         draws, t_A_ms, t_B_ms, dAB_ms, t_A_fin_ms, t_B_fin_ms, flushes_A, flushes_B,
         gpu_A_ms, gpu_B_ms, t_track_ms, dNeto_AB_ms,
         valido_B, neg_hash_ok, neg_sha_ok,
         rt_read_ok, rt_nonzero, rt_eq, rt_zero_ok ? 1 : 0, rt_neg_ok ? 1 : 0,
         sha_a[0], sha_a[1], sha_a[2], sha_a[3],
         sha_b[0], sha_b[1], sha_b[2], sha_b[3],
         sha_neg[0], sha_neg[1], sha_neg[2], sha_neg[3],
         sha_zero[0], sha_zero[1], sha_zero[2], sha_zero[3],
         sha_a2[0], sha_a2[1], sha_a2[2], sha_a2[3], det_a,
         neg_omitted_draws, neg_omitted_disp);
     if (cp_n > 0 && static_cast<size_t>(cp_n) < sizeof(cp_line)) {
      std::fprintf(stderr, "%s", cp_line);
      std::fflush(stderr);
      if (lift_session_append_profile) {
       (void)lift_session_append_profile(cp_line, static_cast<unsigned long>(cp_n), 1);
      }
     }
    } else {
     const uint32_t f = g_cp_ab_arm_frames.fetch_add(1, std::memory_order_relaxed);
     if (f == 9) {
      me1_cp_ab_snapshot_regs();
      me1_cp_ab_set_capture_a(1);
      g_cp_ab_capturing.store(true, std::memory_order_release);
     }
    }
   }
#endif
#if ME1_FASE0_DIAG
   if (image_presented) {
#ifndef ME1_FASE0_NO_RUNTIME
    std::array<uint64_t, 6> counts{};
    AmdGpu::Fase0TakeCp(counts);
    for (size_t i = 0; i < counts.size(); ++i) c.fase0_cp[i] += counts[i];
    VideoCore::Fase0SamplePages(c.fase0_compared, c.fase0_changed);
#endif
    ++c.fase0_frames;
    c.fase0_last_pub = presentation_host_sequence;
   }
#endif
   static uint64_t t8_occl_frames = 0;
#ifdef ME1_TUNE_MENU
   static uint64_t t8_occl_draws_accum = 0;
   t4660_frame_draws = t8_take_draw_count ? t8_take_draw_count() : 0;
   t8_occl_draws_accum += t4660_frame_draws;
   if (++t8_occl_frames >= 60) {
    const uint64_t draws = t8_occl_draws_accum;
    t8_occl_draws_accum = 0;
#else
   if (++t8_occl_frames >= 60) {
    const uint64_t draws = t8_take_draw_count ? t8_take_draw_count() : 0;
#endif
    const double draws_f = static_cast<double>(draws) / static_cast<double>(t8_occl_frames);
    char oline[512];
    int on = 0;
#ifdef T8_OCCLUSION_QUERY
    const auto os = T8::OcclusionQuery::TakeStats();
    on = std::snprintf(
        oline, sizeof(oline),
        "OCCL_STATS frames=%llu draws=%llu draws/f=%.1f occl_issued=%llu occl_real=%llu occl_synth=%llu occl_zero=%llu occl_end_prevalid=%llu occl_timeout=%llu\n",
        static_cast<unsigned long long>(t8_occl_frames),
        static_cast<unsigned long long>(draws), draws_f,
        static_cast<unsigned long long>(os.issued),
        static_cast<unsigned long long>(os.real),
        static_cast<unsigned long long>(os.synth),
        static_cast<unsigned long long>(os.zero),
        static_cast<unsigned long long>(os.end_prevalid),
        static_cast<unsigned long long>(os.timeout));
#elif defined(T8_OCCL_UPSTREAM) && T8_OCCL_UPSTREAM
    const auto os = c.rasterizer->TakeOcclusionStats();
    const double ms_avg = os.published
                              ? (static_cast<double>(os.ns_end_to_publish_sum) /
                                 static_cast<double>(os.published) / 1e6)
                              : 0.0;
    const double ms_max = static_cast<double>(os.ns_end_to_publish_max) / 1e6;
    on = std::snprintf(
        oline, sizeof(oline),
        "OCCL_STATS frames=%llu draws=%llu draws/f=%.1f occl_issued=%llu occl_published=%llu occl_lost=%llu reissued_unpublished=%llu lat_f0=%llu lat_f1=%llu lat_f2=%llu lat_f3p=%llu ms_end_to_publish_avg=%.3f ms_end_to_publish_max=%.3f pool_ready=%d host_query_reset=%d has_reset_fn=%d\n",
        static_cast<unsigned long long>(t8_occl_frames),
        static_cast<unsigned long long>(draws), draws_f,
        static_cast<unsigned long long>(os.issued),
        static_cast<unsigned long long>(os.published),
        static_cast<unsigned long long>(os.lost),
        static_cast<unsigned long long>(os.reissued_unpublished),
        static_cast<unsigned long long>(os.lat_f0),
        static_cast<unsigned long long>(os.lat_f1),
        static_cast<unsigned long long>(os.lat_f2),
        static_cast<unsigned long long>(os.lat_f3p),
        ms_avg, ms_max,
        os.pool_ready ? 1 : 0,
        os.host_query_reset ? 1 : 0,
        os.has_reset_fn ? 1 : 0);
#else
    on = std::snprintf(
        oline, sizeof(oline),
        "DRAW_STATS frames=%llu draws=%llu draws/f=%.1f\n",
        static_cast<unsigned long long>(t8_occl_frames),
        static_cast<unsigned long long>(draws), draws_f);
#endif
    t8_occl_frames = 0;
    if (on > 0 && static_cast<size_t>(on) < sizeof(oline) && lift_session_append_profile) {
     (void)lift_session_append_profile(oline, static_cast<unsigned long>(on), 1);
    }
   }
   PublishHudPass();
   T633::Flush();
#ifdef __SWITCH__
   T487::FrameBoundary(*c.scheduler,*c.instance);
#endif
  });
#if defined(LIFT_EARLYFLIP_C2) && LIFT_EARLYFLIP_C2
   }
#endif
#if ME1_FASE0_DIAG
  if (image_presented && presentation_host_sequence >= 450 &&
      (presentation_host_sequence - 450) % 180 == 0) {
#ifndef ME1_FASE0_NO_GPU
   fase0_log = c.TakeFase0();
#endif
   fase0_pub = presentation_host_sequence;
  }
#endif
  const auto now=T8::Profile::Now();
  const auto f=last_flip_ns?now-last_flip_ns:0;last_flip_ns=now;
  uint64_t cp_frame_ns=0;
#ifdef __SWITCH__
  // Kernel CPU ticks count actual CP execution, excluding time blocked on GPU.
  static uint32_t previous_handle=0; static uint64_t previous_ticks=0;
  uint32_t cp_handle=lift_2c0_role_handle(LIFT_2C0_CP); u64 cp_ticks=0;
  if(cp_handle && R_SUCCEEDED(svcGetInfo(&cp_ticks,InfoType_ThreadTickCount,cp_handle,TickCountInfo_Total))) {
   if(cp_handle==previous_handle && cp_ticks>=previous_ticks) cp_frame_ns=armTicksToNs(cp_ticks-previous_ticks);
   previous_handle=cp_handle; previous_ticks=cp_ticks;
  } else {previous_handle=0; previous_ticks=0;}
#else
  cp_frame_ns=T8::Profile::cp.exchange(0);
#endif
#ifdef ME1_TUNE_MENU
  double t4660_cpu_main_ms=0.0, t4660_gpu_ms=0.0;
#endif
  {
   std::lock_guard lock(hud_measurement_mutex);
   auto& h=hud_measurement_cache; h.frames=1; h.valid&=~31u;
#ifdef __SWITCH__
   if(cp_handle && previous_handle==cp_handle && cp_frame_ns) {h.cp_cpu_ns=cp_frame_ns;h.valid|=T8HudCpCpu;}
#endif
#ifdef __SWITCH__
   static uint32_t old_guest_handle=0;static uint64_t old_guest_ticks=0;
   const auto gh=lift_2c0_role_handle(LIFT_2C0_GUEST);u64 gt=0;
   if(gh && R_SUCCEEDED(svcGetInfo(&gt,InfoType_ThreadTickCount,gh,TickCountInfo_Total))) {
    if(gh==old_guest_handle && gt>=old_guest_ticks) {h.guest_cpu_ns=armTicksToNs(gt-old_guest_ticks);h.valid|=T8HudGuestCpu;}
    old_guest_handle=gh;old_guest_ticks=gt;
   } else {old_guest_handle=0;old_guest_ticks=0;}
#endif
   // Existing asynchronous timestamp totals describe completed submissions, not frames.
   static uint64_t old_gpu=0,old_submits=0;
   const auto gn=T8::Profile::gpu_ns.load(), gs=T8::Profile::gpu_ts_submits.load();
   h.gpu_submits=gs-old_submits;h.gpu_elapsed_ns=gn-old_gpu;
   if(h.gpu_submits)h.valid|=T8HudGpuElapsed;
   old_gpu=gn;old_submits=gs;hud_publish_ns=now;
#ifdef ME1_TUNE_MENU
   if(h.valid & T8HudGuestCpu) t4660_cpu_main_ms=static_cast<double>(h.guest_cpu_ns)/1e6;
   if(h.valid & T8HudGpuElapsed) t4660_gpu_ms=static_cast<double>(h.gpu_elapsed_ns)/1e6;
#endif
  }
#ifdef ME1_TUNE_MENU
  {
   uint32_t rt_w = 0, rt_h = 0, vp_w = 0, vp_h = 0;
   me1_tune_get_frame_resolution(&rt_w, &rt_h, &vp_w, &vp_h);
   me1_tune_set_frame_resolution(rt_w, rt_h, vp_w, vp_h);
   me1_tune_present_tick(presentation_host_sequence,
                         static_cast<double>(now)/1e9,
                         f>0 ? static_cast<double>(f)/1e6 : 0.0,
                         static_cast<double>(t4660_frame_draws),
                         t4660_cpu_main_ms,
                         static_cast<double>(cp_frame_ns)/1e6,
                         t4660_gpu_ms);
  }
#endif
  delta=LiftVcProfile{1,f,cp_frame_ns,
   T8::Profile::scan.exchange(0),T8::Profile::upload.exchange(0),wait_gpu_idle_ns.exchange(0)+finish_ns.exchange(0)+wait_idle_ns.exchange(0),
   T8::Profile::finish.exchange(0),api_fail.exchange(0),api_wait.exchange(0),
   dc.bytes_hashed,dc.invalidations,dc.gen_skips,dc.t8_scan_unmapped,dc.t8_never_gpu_modified,dc.t8_upload_unscanned};
   c.cache_boundary=true;measurement.stage=5;
  }catch(const std::exception& error){
   std::snprintf(message,sizeof(message),"%s",error.what());
   present_result=-EIO;
  }
  if(present_result){
#if defined(LIFT_EARLYFLIP_C2) && LIFT_EARLYFLIP_C2
   char fline[320];
   std::snprintf(fline,sizeof(fline),"C2_PRESENT_FAIL where=vc_present_at rc=%d msg=%s",present_result,message);
   if(lift_session_log_line)lift_session_log_line(fline);
#endif
   T2736::Emit(RV_ERROR,nullptr,nullptr,nullptr,0,nullptr,0,0,0,8,message,std::strlen(message));T2736::Fail(8);
   T8::Profile::snapshots.Error("present",message);
  }
 }
 auto identity=T3059::End(measurement,present_result);
#if T8_CP_PROF_DEFAULT != 0
 if (g_cp_prof_normandy_active.load(std::memory_order_acquire) &&
     T8::CpProf::g_state.finalized.load(std::memory_order_relaxed) == 0) {
  const uint64_t npub = g_cp_prof_normandy_pubs.fetch_add(1, std::memory_order_relaxed) + 1;
  if ((npub % 180ull) == 0ull && lift_session_append_profile) {
   const T8::CpProf::Snapshot snap = T8::CpProf::CaptureSnapshot(false);
   if (snap.enabled) {
    char line[256];
    const double self_us = static_cast<double>(snap.total_self_ns) / 1000.0;
    const double us_draw = snap.draws ? (self_us / static_cast<double>(snap.draws)) : 0.0;
    const int n = std::snprintf(
        line, sizeof(line),
        "CP_TOP20_WIN pubs=%llu draws=%llu dispatches=%llu submits=%llu self_us=%.1f us_draw=%.2f\n",
        static_cast<unsigned long long>(npub),
        static_cast<unsigned long long>(snap.draws),
        static_cast<unsigned long long>(snap.dispatches),
        static_cast<unsigned long long>(snap.submits),
        self_us, us_draw);
    if (n > 0 && static_cast<size_t>(n) < sizeof(line)) {
     (void)lift_session_append_profile(line, static_cast<unsigned long>(n), 1);
    }
   }
  }
 }
#endif
 T8::Profile::snapshots.PublishOutcome(delta,identity.generation,identity.id,identity.state,1,sequence,false,image_presented,presentation_host_sequence);
 lift_joint_present_end(identity.generation,identity.id,identity.state);
#if defined(LIFT_PRESENT_TRACE) && LIFT_PRESENT_TRACE
 g_vc_present_phase.store(0,std::memory_order_relaxed);
#endif
#if ME1_FASE0_DIAG
 serial.unlock();
 if (fase0_pub) {
  char path[512];
  FILE* file = lift_session_path && lift_session_path(path, sizeof(path), "fase0-diag.txt")
                 ? std::fopen(path, "a") : nullptr;
  FILE* out = file ? file : stderr;
#ifndef ME1_FASE0_NO_GPU
  std::fwrite(fase0_log.data(), 1, fase0_log.size(), out);
#endif
#ifndef ME1_FASE0_NO_RUNTIME
  if (lift_fase0_producer_dump) lift_fase0_producer_dump(out, fase0_pub);
#endif
  if (file) std::fclose(file);
 }
#endif
#ifdef ME1_F1_SH_GEN_VERIFY
 if (serial.owns_lock()) serial.unlock();
 if (image_presented && presentation_host_sequence > 0 &&
     (presentation_host_sequence % 180) == 0 && t8_f1_sh_gen_verify_take) {
  uint64_t draws = 0, would_skip = 0, mismatches = 0, shader_mm = 0, state_mm = 0, fail_mm = 0;
  t8_f1_sh_gen_verify_take(&draws, &would_skip, &mismatches, &shader_mm, &state_mm, &fail_mm);
  char vline[256];
  const int vn = std::snprintf(
      vline, sizeof(vline),
      "F1_SH_GEN_VERIFY pub=%llu draws=%llu would_skip=%llu mismatches=%llu shader=%llu state=%llu fail=%llu\n",
      (unsigned long long)presentation_host_sequence, (unsigned long long)draws,
      (unsigned long long)would_skip, (unsigned long long)mismatches,
      (unsigned long long)shader_mm, (unsigned long long)state_mm,
      (unsigned long long)fail_mm);
  if (vn > 0 && static_cast<size_t>(vn) < sizeof(vline)) {
   if (lift_session_append_profile) {
    (void)lift_session_append_profile(vline, static_cast<unsigned long>(vn), 1);
   } else {
    std::fwrite(vline, 1, static_cast<size_t>(vn), stderr);
   }
  }
 }
#endif
#ifdef ME1_ORBIS_RHI_P1B_MEASURE
 if (image_presented && presentation_host_sequence > 0 &&
     (presentation_host_sequence % 180) == 0 &&
     (orbis_rhi_p1b_take_stages || orbis_rhi_p1b_take_tex || orbis_rhi_p1b_take_buf)) {
  uint64_t sc = 0, se = 0, sh1 = 0, sh64 = 0, sem = 0, sns = 0, shns = 0, skns = 0;
  uint64_t tc = 0, te = 0, th1 = 0, th64 = 0, tem = 0, tt64 = 0, ts64 = 0, tns = 0, thns = 0, tkns = 0;
  uint64_t bc = 0, be = 0, bh1 = 0, bh64 = 0, bem = 0, bns = 0, bhns = 0, bkns = 0;
  if (orbis_rhi_p1b_take_stages) {
   orbis_rhi_p1b_take_stages(&sc, &se, &sh1, &sh64, &sem, &sns, &shns, &skns);
  }
  if (orbis_rhi_p1b_take_tex) {
   orbis_rhi_p1b_take_tex(&tc, &te, &th1, &th64, &tem, &tt64, &ts64, &tns, &thns, &tkns);
  }
  if (orbis_rhi_p1b_take_buf) {
   orbis_rhi_p1b_take_buf(&bc, &be, &bh1, &bh64, &bem, &bns, &bhns, &bkns);
  }
  char pline[768];
  const int pn = std::snprintf(
      pline, sizeof(pline),
      "[orbis-rhi-p1b0] pub=%llu stg(c=%llu e=%llu h1=%llu h64=%llu em=%llu ns=%llu h64ns=%llu kns=%llu) "
      "tex(c=%llu e=%llu h1=%llu h64=%llu em=%llu t64=%llu s64=%llu ns=%llu h64ns=%llu kns=%llu) "
      "buf(c=%llu e=%llu h1=%llu h64=%llu em=%llu ns=%llu h64ns=%llu kns=%llu)\n",
      (unsigned long long)presentation_host_sequence,
      (unsigned long long)sc, (unsigned long long)se, (unsigned long long)sh1,
      (unsigned long long)sh64, (unsigned long long)sem, (unsigned long long)sns,
      (unsigned long long)shns, (unsigned long long)skns,
      (unsigned long long)tc, (unsigned long long)te, (unsigned long long)th1,
      (unsigned long long)th64, (unsigned long long)tem, (unsigned long long)tt64,
      (unsigned long long)ts64, (unsigned long long)tns, (unsigned long long)thns,
      (unsigned long long)tkns,
      (unsigned long long)bc, (unsigned long long)be, (unsigned long long)bh1,
      (unsigned long long)bh64, (unsigned long long)bem, (unsigned long long)bns,
      (unsigned long long)bhns, (unsigned long long)bkns);
  if (pn > 0 && static_cast<size_t>(pn) < sizeof(pline)) {
   if (lift_session_append_profile) {
    (void)lift_session_append_profile(pline, static_cast<unsigned long>(pn), 1);
   } else {
    std::fwrite(pline, 1, static_cast<size_t>(pn), stderr);
   }
  }
 }
#endif
#ifdef ME1_ORBIS_RHI_P1B_STAGES_VERIFY
 if ((presentation_host_sequence % 180) == 0 && orbis_rhi_p1b_stg_take) {
  uint64_t c = 0, e = 0, h1 = 0, h64 = 0, miss = 0, mm = 0, mask = 0, mm_state = 0;
  uint64_t ns = 0, h64ns = 0, kns = 0;
  orbis_rhi_p1b_stg_take(&c, &e, &h1, &h64, &miss, &mm, &mask, &mm_state, &ns, &h64ns, &kns);
  char sline[384];
  const int sn =
      (mm > 0)
          ? std::snprintf(
                sline, sizeof(sline),
                "[orbis-rhi-p1b-stg] pub=%llu c=%llu e=%llu h1=%llu h64=%llu miss=%llu mm=%llu "
                "mm_state=%llu mask=0x%llx ns=%llu h64ns=%llu kns=%llu\n",
                (unsigned long long)presentation_host_sequence, (unsigned long long)c,
                (unsigned long long)e, (unsigned long long)h1, (unsigned long long)h64,
                (unsigned long long)miss, (unsigned long long)mm, (unsigned long long)mm_state,
                (unsigned long long)mask, (unsigned long long)ns, (unsigned long long)h64ns,
                (unsigned long long)kns)
          : std::snprintf(
                sline, sizeof(sline),
                "[orbis-rhi-p1b-stg] pub=%llu c=%llu e=%llu h1=%llu h64=%llu miss=%llu mm=%llu "
                "mm_state=%llu ns=%llu h64ns=%llu kns=%llu\n",
                (unsigned long long)presentation_host_sequence, (unsigned long long)c,
                (unsigned long long)e, (unsigned long long)h1, (unsigned long long)h64,
                (unsigned long long)miss, (unsigned long long)mm, (unsigned long long)mm_state,
                (unsigned long long)ns,
                (unsigned long long)h64ns, (unsigned long long)kns);
  if (sn > 0 && static_cast<size_t>(sn) < sizeof(sline)) {
   if (lift_session_append_profile) {
    (void)lift_session_append_profile(sline, static_cast<unsigned long>(sn), 1);
   } else {
    std::fwrite(sline, 1, static_cast<size_t>(sn), stderr);
   }
  }
 }
#endif
#ifdef ME1_ORBIS_RHI_P1B_BINDTEX_VERIFY
 if (orbis_rhi_p1b_tex_take && (presentation_host_sequence % 180ULL) == 0ULL) {
  uint64_t tot = 0, el = 0, h1 = 0, h64 = 0, miss = 0, mm = 0, mask = 0, kns = 0;
  orbis_rhi_p1b_tex_take(&tot, &el, &h1, &h64, &miss, &mm, &mask, &kns);
  char tline[256];
  int tn = 0;
  if (mm > 0) {
   tn = std::snprintf(
       tline, sizeof(tline),
       "[orbis-rhi-p1b1-tex] pub=%llu mismatches=%llu h1=%llu h64=%llu miss=%llu el=%llu "
       "tot=%llu kns=%llu mask=0x%llx\n",
       static_cast<unsigned long long>(presentation_host_sequence),
       static_cast<unsigned long long>(mm), static_cast<unsigned long long>(h1),
       static_cast<unsigned long long>(h64), static_cast<unsigned long long>(miss),
       static_cast<unsigned long long>(el), static_cast<unsigned long long>(tot),
       static_cast<unsigned long long>(kns), static_cast<unsigned long long>(mask));
  } else {
   tn = std::snprintf(
       tline, sizeof(tline),
       "[orbis-rhi-p1b1-tex] pub=%llu mismatches=%llu h1=%llu h64=%llu miss=%llu el=%llu "
       "tot=%llu kns=%llu\n",
       static_cast<unsigned long long>(presentation_host_sequence),
       static_cast<unsigned long long>(mm), static_cast<unsigned long long>(h1),
       static_cast<unsigned long long>(h64), static_cast<unsigned long long>(miss),
       static_cast<unsigned long long>(el), static_cast<unsigned long long>(tot),
       static_cast<unsigned long long>(kns));
  }
  if (tn > 0 && static_cast<size_t>(tn) < sizeof(tline)) {
   if (lift_session_append_profile) {
    (void)lift_session_append_profile(tline, static_cast<unsigned long>(tn), 1);
   } else {
    std::fwrite(tline, 1, static_cast<size_t>(tn), stderr);
   }
  }
 }
#endif
 return present_result;
}
extern "C" int lift_vc_presentation_snapshot(LiftVcPresentationSnapshot* out){
 if(!out || out->size!=sizeof(*out) || out->version!=1)return 0;
 return T8::Profile::snapshots.ReadPresentation(*out);
}
extern "C" void lift_vc_note_fast_invalidation(void){ ++T400::fast; }
extern "C" void lift_vc_invalidate_memory(uint64_t address,size_t size){
 // External guest/HLE producer only: renderer CP callbacks do not call this ABI.
 // Full queue is backpressure. NEVER acquire api_mutex while holding queue.mutex.
 const auto result=invalidations.Push(address,size);
 if(result.state!=T8::InvalidationQueue::State::Full)return;
#if T8_INVAL_DIAG
 const auto ov_t0=T8::Profile::Now();
#endif
 (void)invoke("invalidate_overflow",ApiSite::InvalidateOverflow,[&]{
  if(!invalidations.Current(result.session))return; // old session already torn down
  auto& c=active();
  apply_invalidations(c);
  // Incoming range was validated under the same session's queue lock, but not queued.
  // Apply it directly so other producers cannot refill our freed slot first.
  try {run_on_gpu(c,[&]{
   require(range(address,size),"overflow invalidation outside arena backing");
   c.rasterizer->InvalidateMemory(address,size);
 
  });}catch(...){c.faulted=true;throw;}
 });
#if T8_INVAL_DIAG
 invalidations.RecordOverflowNs(T8::Profile::Now()-ov_t0);
#endif
}
extern "C" void lift_vkpc_format(char* out,size_t cap){
 std::snprintf(out,cap,"vkpc_saves=%llu vkpc_save_ms=%.3f vkpc_bytes=%llu vkpc_first_skip=%s vkpc_skip=%s vkpc_profile=%s vkpc_errno=%d vkpc_skip_empty=%llu vkpc_skip_clean=%llu vkpc_skip_interval=%llu vkpc_write_errors=%llu",
 (unsigned long long)T521::saves.load(std::memory_order_relaxed),
 T521::save_ns.load(std::memory_order_relaxed)/1e6,
 (unsigned long long)T521::bytes.load(std::memory_order_relaxed),
 T521::ReasonName(T521::first_skip.load()),T521::ReasonName(T521::last_skip.load()),
 T8::Cache::ProfileStatusName(),T8::Cache::profile_errno.load(),
 (unsigned long long)T521::skip_counts[unsigned(T521::Reason::EmptyDirectory)].load(),
 (unsigned long long)T521::skip_counts[unsigned(T521::Reason::NoNewPipelines)].load(),
 (unsigned long long)T521::skip_counts[unsigned(T521::Reason::Interval)].load(),
 (unsigned long long)T521::skip_counts[unsigned(T521::Reason::WriteError)].load());
}
extern "C" int lift_vc_profile_error_snapshot(LiftVcProfileError* out){
 return out && T8::Profile::snapshots.ReadError(*out);
}
extern "C" int lift_capture_present_trace_adopt(){std::lock_guard g(T3059::mutex);T3059::capture_tracked=true;return lift_capture_io_adopt(T3059::file);}
#ifdef T8_DRAW_PIPE
struct DrawPipeBaseline {
 bool valid = false;
 uint64_t frames = 0;
 u64 packets = 0;
 u64 drains = 0;
 u64 drain_cycles = 0;
 u64 busy_cycles = 0;
 std::array<u64, Vulkan::DrawPipe::NumReasons> cycles_by_reason{};
};
static DrawPipeBaseline g_draw_pipe_baseline{};
#endif


extern "C" void lift_pc_sampler_mark_normandy(void) __attribute__((weak));

extern "C" void lift_vc_present_mark(){
 T3059::Mark();
 T8::CpProf::Reset();
 if (lift_pc_sampler_mark_normandy) lift_pc_sampler_mark_normandy();
 g_cp_prof_normandy_pubs.store(0, std::memory_order_relaxed);
 g_cp_prof_normandy_active.store(1, std::memory_order_release);
#ifdef ME1_CP_DIFF_BENCH
 if (!g_cp_ab_done.load(std::memory_order_relaxed)) {
  g_cp_ab_arm_frames.store(0, std::memory_order_relaxed);
  g_cp_ab_armed.store(true, std::memory_order_release);
 }
#endif
#ifdef T8_DRAW_PIPE
 ApiLock lock(api_mutex,ApiSite::DrawPipeBaseline);
 if(context && context->rasterizer){
  if(const auto* dp = context->rasterizer->GetDrawPipe()){
   LiftVcProfile prof{};
   g_draw_pipe_baseline.frames = T8::Profile::snapshots.Read(prof) ? prof.frames : 0;
   g_draw_pipe_baseline.packets = dp->packets;
   g_draw_pipe_baseline.drains = dp->drains;
   g_draw_pipe_baseline.drain_cycles = dp->drain_cycles;
   g_draw_pipe_baseline.busy_cycles = dp->busy_cycles.load(std::memory_order_relaxed);
   g_draw_pipe_baseline.cycles_by_reason = dp->cycles_by_reason;
   g_draw_pipe_baseline.valid = true;
  }
 }
#endif
}
extern "C" void lift_vc_present_close(){T3059::Close();t8_cp_prof_finalize_and_emit();}
extern "C" int lift_vc_present_boundary(uint64_t* id){return id && T3059::Boundary(id);}
extern "C" int lift_vc_present_snapshot(LiftVcPresentSnapshot* out){return out && T8::Profile::snapshots.ReadPresent(*out);}
extern "C" int lift_vc_profile_snapshot(LiftVcProfile* out){
 return out && T8::Profile::snapshots.Read(*out);
}

extern "C" void lift_vc_shutdown_set_fatal_sink(LiftVcShutdownFatalSink sink,void* ctx){T8::Profile::snapshots.SetFatalSink(sink,ctx);}
extern "C" int lift_vc_shutdown_snapshot(LiftVcShutdownStatus* out){return out&&T8::Profile::snapshots.ReadShutdown(*out);}
#ifdef T8_DRAW_PIPE
static double draw_pipe_ticks_to_ms(u64 ticks) noexcept {
#ifdef __SWITCH__
 return static_cast<double>(armTicksToNs(ticks)) / 1e6;
#else
 return static_cast<double>(ticks) / 1e6;
#endif
}

static const char* draw_pipe_reason_name(u32 r, char* buf, size_t cap) {
 switch (r) {
  case Vulkan::DrawPipe::ReasonConstRam: return "ConstRam";
  case Vulkan::DrawPipe::ReasonCommands: return "Commands";
  case Vulkan::DrawPipe::ReasonCompute: return "Compute";
  case Vulkan::DrawPipe::ReasonSubmissionEnd: return "SubEnd";
  case Vulkan::DrawPipe::ReasonDraw: return "Draw";
  case Vulkan::DrawPipe::ReasonRasterizer: return "Rasterizer";
  default: std::snprintf(buf, cap, "PM4_%02x", r); return buf;
 }
}

static u64 draw_pipe_delta(u64 cur, u64 base) noexcept {
 return cur > base ? cur - base : 0;
}

static void emit_draw_pipe_summary(const Vulkan::DrawPipe& pipe, uint64_t frames) {
 const uint64_t denom = frames ? frames : 1;
 const bool has_base = g_draw_pipe_baseline.valid;
 const u64 packets = has_base ? draw_pipe_delta(pipe.packets, g_draw_pipe_baseline.packets) : pipe.packets;
 const u64 drains = has_base ? draw_pipe_delta(pipe.drains, g_draw_pipe_baseline.drains) : pipe.drains;
 const u64 drain_cycles = has_base ? draw_pipe_delta(pipe.drain_cycles, g_draw_pipe_baseline.drain_cycles) : pipe.drain_cycles;
 const u64 busy_raw = pipe.busy_cycles.load(std::memory_order_relaxed);
 const u64 busy_cycles = has_base ? draw_pipe_delta(busy_raw, g_draw_pipe_baseline.busy_cycles) : busy_raw;
 const double drain_ms_f = draw_pipe_ticks_to_ms(drain_cycles) / static_cast<double>(denom);
 const double busy_ms_f = draw_pipe_ticks_to_ms(busy_cycles) / static_cast<double>(denom);
 std::array<std::pair<u64, u32>, 3> top{};
 for (u32 i = 0; i < Vulkan::DrawPipe::NumReasons; ++i) {
  const u64 c = has_base ? draw_pipe_delta(pipe.cycles_by_reason[i], g_draw_pipe_baseline.cycles_by_reason[i]) : pipe.cycles_by_reason[i];
  if (!c) continue;
  for (size_t k = 0; k < top.size(); ++k) {
   if (c > top[k].first) {
    for (size_t j = top.size() - 1; j > k; --j) top[j] = top[j - 1];
    top[k] = {c, i};
    break;
   }
  }
 }
 char b0[16], b1[16], b2[16];
 const char* n0 = top[0].first ? draw_pipe_reason_name(top[0].second, b0, sizeof(b0)) : "none";
 const char* n1 = top[1].first ? draw_pipe_reason_name(top[1].second, b1, sizeof(b1)) : "none";
 const char* n2 = top[2].first ? draw_pipe_reason_name(top[2].second, b2, sizeof(b2)) : "none";
 char line[512];
 const char* build = lift_session_build ? lift_session_build() : "unknown";
 const char* run = lift_session_run ? lift_session_run() : "unknown";
 int n = std::snprintf(
     line, sizeof(line),
     "build=%s run=%s DRAW_PIPE frames=%llu packets=%llu drains=%llu drain_ms_f=%.3f busy_ms_f=%.3f top=%s:%.3f,%s:%.3f,%s:%.3f\n",
     build ? build : "unknown", run ? run : "unknown",
     static_cast<unsigned long long>(frames),
     static_cast<unsigned long long>(packets),
     static_cast<unsigned long long>(drains),
     drain_ms_f, busy_ms_f,
     n0, draw_pipe_ticks_to_ms(top[0].first) / static_cast<double>(denom),
     n1, draw_pipe_ticks_to_ms(top[1].first) / static_cast<double>(denom),
     n2, draw_pipe_ticks_to_ms(top[2].first) / static_cast<double>(denom));
 if (n > 0 && static_cast<size_t>(n) < sizeof(line)) {
  std::fprintf(stderr, "%s", line);
  if (lift_session_append_profile) {
   (void)lift_session_append_profile(line, static_cast<unsigned long>(n), 1);
  }
 }
}

static std::atomic<bool> g_draw_pipe_summary_emitted{false};
static void emit_draw_pipe_summary_once_locked() {
 if (context && context->rasterizer) {
  if (const auto* dp = context->rasterizer->GetDrawPipe()) {
   if (!g_draw_pipe_summary_emitted.exchange(true, std::memory_order_acq_rel)) {
    LiftVcProfile prof{};
    uint64_t frames = T3059::total_frames;
    if (!frames && T8::Profile::snapshots.Read(prof)) {
     frames = g_draw_pipe_baseline.valid ? draw_pipe_delta(prof.frames, g_draw_pipe_baseline.frames) : prof.frames;
    }
    emit_draw_pipe_summary(*dp, frames);
   }
  }
 }
}
#endif

#if T8_INVAL_DIAG
static std::atomic<bool> g_inval_summary_emitted{false};
static void emit_inval_queue_summary_once() {
 if (g_inval_summary_emitted.exchange(true, std::memory_order_acq_rel)) {
  return;
 }
 const auto s = invalidations.DiagSnapshot();
 const char* build = lift_session_build ? lift_session_build() : "unknown";
 const char* run = lift_session_run ? lift_session_run() : "unknown";
 char line[512];
 const double overflow_ms = static_cast<double>(s.overflow_ns) / 1e6;
 int n = std::snprintf(
     line, sizeof(line),
     "build=%s run=%s INVAL_QUEUE cap=%zu large=%d calls=%llu merged=%llu full=%llu overflow_ns=%llu overflow_ms=%.3f takes=%llu take_ranges=%llu max_depth=%llu\n",
     build ? build : "unknown", run ? run : "unknown",
     T8::InvalidationQueue::kCapacity, T8_INVAL_QUEUE_LARGE ? 1 : 0,
     static_cast<unsigned long long>(s.calls),
     static_cast<unsigned long long>(s.merged),
     static_cast<unsigned long long>(s.full),
     static_cast<unsigned long long>(s.overflow_ns),
     overflow_ms,
     static_cast<unsigned long long>(s.takes),
     static_cast<unsigned long long>(s.take_ranges),
     static_cast<unsigned long long>(s.max_depth));
 if (n > 0 && static_cast<size_t>(n) < sizeof(line)) {
  std::fprintf(stderr, "%s", line);
  if (lift_session_append_profile) {
   (void)lift_session_append_profile(line, static_cast<unsigned long>(n), 1);
  }
 }
}
#endif

extern "C" void lift_vc_emit_draw_pipe_summary(void) {
#if T8_INVAL_DIAG
 emit_inval_queue_summary_once();
#endif
#ifdef T8_DRAW_PIPE
 if (g_draw_pipe_summary_emitted.load(std::memory_order_acquire)) {
  return;
 }
 ApiLock lock(api_mutex,ApiSite::DrawPipeSummary);
 emit_draw_pipe_summary_once_locked();
#endif
}

extern "C" void lift_vc_shutdown(){
 std::lock_guard serial(presentation_mutex);
 t8_cp_prof_finalize_and_emit();
 T3059::Stop();
 LiftVcShutdownStatus shutdown{};
 {ApiLock lock(api_mutex,ApiSite::Shutdown);
 if(context){
  if(context->cache_writer.joinable()){context->cache_writer.request_stop();context->cache_writer.join();}
  shutdown=T8::PrepareShutdown([&]{apply_invalidations(*context,true);},[&]{
   context->drain();
   T8::Profile::Scope timer{wait_idle_ns};
   require(context->instance->GetDevice().waitIdle()==vk::Result::eSuccess,"shutdown device idle failed");
  });
  if(!shutdown.drain_completed){
   // No idle guarantee: never run destructors over possibly live CP/GPU resources.
   shutdown.resources_abandoned=1;(void)context.release();
  }
  T8::Profile::snapshots.SetShutdown(shutdown);
  if(shutdown.drain_completed) try{
#ifdef T8_DRAIN_TEST
   if(std::getenv("T8_SHUTDOWN_WAIT_TEST")){context->gpu->CancelAndWaitForTest();std::fprintf(stderr,"T8_DRAIN_STOP_WAIT_OK\n");}
#endif
   if(context->rasterizer){
#ifdef T8_DRAW_PIPE
    emit_draw_pipe_summary_once_locked();
#endif
    auto& pcache=context->rasterizer->GetPipelineCache();
    pcache.Sync();
#if defined(__SWITCH__) || defined(ME1_PC_PIPELINE_CACHE_OVERLAY)
    const auto vk_handle=pcache.Handle();
    if(vk_handle){
     auto [rc,blob]=context->instance->GetDevice().getPipelineCacheData(vk_handle);
     if(rc==vk::Result::eSuccess && blob.size()>=32){
      auto cache_dir=Storage::DataBase::Instance().Directory();
      std::error_code ec;
      std::filesystem::create_directories(cache_dir,ec);
      const auto dst=cache_dir/"vkpc.bin";
      if(cache_dir.empty() || !T8::Cache::Write(dst,blob.data(),blob.size()))
       log_error("cache_write","vkpc replacement failed; previous cache retained");
     }
    }
#endif
   }
  }
  catch(const std::exception& error){log_error("shutdown",error.what());}
  if(shutdown.drain_completed) {for(auto& ps:context->ppm_staging)ps.harvest();context.reset();T8::Cache::Report();}
 }
#if T8_INVAL_DIAG
 emit_inval_queue_summary_once();
#endif
 if(!shutdown.resources_abandoned) clear_arena();
 } // release API before persistence/fatal exit
 T2736::Stop();
 if(shutdown.resources_abandoned){
  try{T8::Profile::snapshots.PersistFatal(shutdown);}catch(...){/* persistence failure cannot cancel fatal exit */}
  std::abort(); // process exit, no C++ teardown; OS reclaims abandoned resources
 }
 Common::Log::Flush();std::fflush(nullptr);
#ifdef __SWITCH__
 if(FILE* log=std::fopen(O2O_DATA_ROOT "t8-upstream.log","a")){if(::fsync(fileno(log))!=0)std::fprintf(stderr,"T8B_ERROR shutdown log fsync failed\n");std::fclose(log);}
#endif
}

extern "C" int lift_vc_is_cp_thread(void);
extern "C" int lift_vc_drain_cp(void){
 if(lift_vc_is_cp_thread())return -EDEADLK;
 return invoke("drain_cp",ApiSite::DrainCp,[&]{
  if(!context)return;
  auto& c=active();
  c.wait_pending();
  if(c.gpu)c.gpu->WaitGpuIdle();
 });
}

#endif // !T8B_SUBMIT_TEST

// Independent cumulative counters: no change to the shared LiftVcProfile ABI.
extern "C" void lift_vc_gpu_hash_metrics(uint64_t* values) {
 values[0]=T8::Profile::gpu_ns.load(std::memory_order_relaxed);
 values[1]=T8::Profile::gpu_ts_submits.load(std::memory_order_relaxed);
 values[2]=T8::Profile::unmap_bumps.load(std::memory_order_relaxed);
 values[3]=T8::Profile::pages_never.load(std::memory_order_relaxed);
 values[4]=T8::Profile::pages_known_rehash.load(std::memory_order_relaxed);
}

// Strong Level 2 facade; shared implementation is also exercised by host tests.
#include "t8_overlay_bridge.inc"

extern "C" void t8_phase0_counters(uint64_t* dst, size_t count) {
 if (!dst || count<11) return;
 dst[0]=T8::Profile::submits.load(std::memory_order_relaxed);
 dst[1]=T8::Profile::fin_eop.load(std::memory_order_relaxed);
 dst[2]=T8::Profile::fin_relmem.load(std::memory_order_relaxed);
 dst[3]=T8::Profile::fin_buf.load(std::memory_order_relaxed);
 dst[4]=T8::Profile::fin_img.load(std::memory_order_relaxed);
 dst[5]=T8::Profile::fin_present.load(std::memory_order_relaxed);
 dst[6]=T8::Profile::fin_other.load(std::memory_order_relaxed);
 dst[7]=T8::Profile::img_upload_bytes.load(std::memory_order_relaxed);
 dst[8]=T8::Profile::rt_reuploads.load(std::memory_order_relaxed);
 dst[9]=T8::Profile::t450_gpu_dirty_marks.load(std::memory_order_relaxed);
 dst[10]=T8::Profile::stencil_refreshes.load(std::memory_order_relaxed);
 if (count>=13) {
  dst[11]=T8::Profile::stencil_clear_fast.load(std::memory_order_relaxed);
  dst[12]=T8::Profile::stencil_copy_fallback.load(std::memory_order_relaxed);
 }
}

extern "C" void t497_cp_counters(uint64_t* dst, size_t count) {
 if (!dst || count < 6) return;
 std::atomic<uint64_t>* const counters[] = {&T8::Profile::cp_pm4_ns, &T8::Profile::cp_t351_flush_ns,
  &T8::Profile::cp_upload_ns, &T8::Profile::cp_detile_ns, &T8::Profile::cp_stencil_ns, &T8::Profile::cp_submit_ns};
 for (size_t i=0; i<6; ++i) dst[i]=counters[i]->load(std::memory_order_relaxed);
}

extern "C" int lift_vc_is_cp_thread(void){return context && context->gpu && context->gpu->IsCpThread();}

extern "C" void t8_cp_prof_finalize_and_emit(void) {
  if (T8::CpProf::g_state.finalized.exchange(1, std::memory_order_acq_rel) != 0) {
    return;
  }
  const T8::CpProf::Snapshot snap = T8::CpProf::CaptureSnapshot(true);
  if (!snap.enabled) {
    return;
  }
  const char* build = lift_session_build ? lift_session_build() : "unknown";
  const char* run = lift_session_run ? lift_session_run() : "unknown";
  char json[16384];
  const size_t jlen = T8::CpProf::FormatJson(snap, build, run, json, sizeof(json));
  char path[512];
  if (jlen > 0 && lift_session_path && lift_session_path(path, sizeof(path), "r0-cp-top20.json")) {
    const int fd = ::open(path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd >= 0) {
      size_t off = 0;
      while (off < jlen) {
        const ssize_t w = ::write(fd, json + off, jlen - off);
        if (w <= 0) { break; }
        off += static_cast<size_t>(w);
      }
      ::fsync(fd);
      ::close(fd);
    }
  }
  if (lift_session_append_profile) {
    char line[512];
    const double self_us = static_cast<double>(snap.total_self_ns) / 1000.0;
    const double us_draw = snap.draws ? (self_us / static_cast<double>(snap.draws)) : 0.0;
    int n = std::snprintf(
        line, sizeof(line),
        "build=%s run=%s CP_TOP20 enabled=1 draws=%llu dispatches=%llu submits=%llu self_us=%.1f us_draw=%.2f ovf=%llu unm=%llu\n",
        build ? build : "unknown", run ? run : "unknown",
        static_cast<unsigned long long>(snap.draws),
        static_cast<unsigned long long>(snap.dispatches),
        static_cast<unsigned long long>(snap.submits),
        self_us, us_draw,
        static_cast<unsigned long long>(snap.overflow),
        static_cast<unsigned long long>(snap.unmatched));
    if (n > 0 && static_cast<size_t>(n) < sizeof(line)) {
      (void)lift_session_append_profile(line, static_cast<unsigned long>(n), 1);
    }
    uint32_t emitted = 0;
    for (uint16_t i = 0; i < T8::CpProf::kNumScopes && emitted < 32; ++i) {
      const uint16_t id = snap.order[i];
      if (snap.calls[id] == 0) { continue; }
      const double su = static_cast<double>(snap.self_ns[id]) / 1000.0;
      const double tu = static_cast<double>(snap.total_ns[id]) / 1000.0;
      const double ud = snap.draws ? (su / static_cast<double>(snap.draws)) : 0.0;
      n = std::snprintf(
          line, sizeof(line),
          "CP_TOP20_ROW rank=%u name=%s self_us=%.1f total_us=%.1f calls=%llu us_draw=%.3f\n",
          emitted + 1, T8::CpProf::kScopeNames[id], su, tu,
          static_cast<unsigned long long>(snap.calls[id]), ud);
      if (n > 0 && static_cast<size_t>(n) < sizeof(line)) {
        (void)lift_session_append_profile(line, static_cast<unsigned long>(n), 1);
      }
      ++emitted;
    }
  }
}
