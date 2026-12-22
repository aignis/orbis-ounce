// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "lift_renderer_settings.h"
extern "C" unsigned lift_capture_phase(void) __attribute__((weak));
namespace T3348 {
struct Row {uint64_t capture;unsigned phase;LiftRendererSettings settings;};
inline std::mutex mutex;inline std::array<Row,32> rows;inline unsigned used;inline uint64_t capture,loss;
inline void Observe(){
 const auto id=lift_capture_reserved_id();if(!id||!lift_capture_phase)return;
 const auto phase=lift_capture_phase();std::lock_guard g(mutex);
 if(id!=capture){capture=id;used=0;loss=0;}
 if(used&&rows[used-1].phase==phase)return;
 if(used==rows.size()){++loss;return;}
 auto& r=rows[used++];r={};r.capture=id;r.phase=phase;r.settings.size=sizeof(r.settings);r.settings.version=1;
 lift_vc_renderer_settings_snapshot(&r.settings);
}
inline void Write(FILE* f){std::lock_guard g(mutex);
 for(unsigned i=0;i<used;i++){const auto&r=rows[i];const auto&s=r.settings;const auto&t=s.runtime;
 fprintf(f,"{\"kind\":\"renderer_settings_phase\",\"schema\":1,\"capture\":%llu,\"phase\":%u,\"sampled_ns\":%llu,\"flags\":%u,\"runtime_revision\":%llu,\"runtime_valid\":%u,\"fps_requested\":%u,\"fps_applied\":%u,\"hud\":%u,\"diagnostic\":%u,\"requested_width\":%u,\"requested_height\":%u,\"boot_height\":%u,\"config_status\":%u,\"dimension_state\":%u,\"pass_width\":%u,\"pass_height\":%u,\"pass_origin\":%u,\"pass_ns\":%llu,\"output_width\":%u,\"output_height\":%u,\"output_ns\":%llu,\"diag_revision\":%llu,\"diag_known\":%u,\"diag_effective\":%u,\"diag_options\":[%u,%u,%u,%u,%u,%u]}\n",
 (unsigned long long)r.capture,r.phase,(unsigned long long)s.sampled_ns,s.flags,(unsigned long long)t.revision,t.valid,t.fps_requested,t.fps_effective,t.hud,t.diagnostic,t.requested_width,t.requested_height,t.boot_height,t.config_status,s.dimension_state,s.pass_width,s.pass_height,s.pass_origin,(unsigned long long)s.pass_ns,s.output_width,s.output_height,(unsigned long long)s.output_ns,(unsigned long long)s.diag.revision,s.diag.known_mask,s.diag.effective_mask,s.diag.option[0],s.diag.option[1],s.diag.option[2],s.diag.option[3],s.diag.option[4],s.diag.option[5]);
 }
 fprintf(f,"{\"kind\":\"renderer_settings_closed\",\"count\":%u,\"loss\":%llu}\n",used,(unsigned long long)loss);
}
}
