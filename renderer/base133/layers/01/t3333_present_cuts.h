// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "t3318_clock.h"
#include "t8_frame_profile.h"
#include <array>
namespace T3333 {
struct Row {uint64_t cut;LiftClockPoint clock;LiftVcPresentationSnapshot presentation;};
inline std::mutex mutex;inline std::array<Row,16> rows;inline unsigned used;inline uint64_t capture,next_cut,loss;
// Called from the existing runtime cut->present_snapshot edge. The ledger getter
// returns ONLY the exact most recently published cut. No new clock read or endpoint.
inline void Observe(){
 std::lock_guard g(mutex);const auto id=lift_capture_reserved_id();if(!id)return;
 if(capture!=id){capture=id;next_cut=used=loss=0;}
 LiftClockPoint p{};if(!lift_frame_clock_endpoint(id,next_cut,&p))return;
 if(used==rows.size()){++loss;return;}
 auto& row=rows[used++];row={};row.cut=next_cut++;row.clock=p;
 T8::Profile::snapshots.ReadPresentation(row.presentation);
}
inline void Write(FILE* f){
 std::lock_guard g(mutex);if(!used)return;
 for(unsigned i=0;i<used;i++){const auto&r=rows[i];const auto&s=r.presentation;
  fprintf(f,"{\"kind\":\"presentation_cut\",\"schema\":1,\"cut\":%llu,\"endpoint\":",(unsigned long long)r.cut);lift_clock_json(f,r.clock);
  fprintf(f,",\"valid\":%u,\"generation\":%llu,\"sequence\":%llu,\"completed\":%llu,\"images\":%llu,\"blanks\":%llu,\"failed\":%llu,\"host_sequence\":%llu,\"publication_order\":\"before_current_present_final_publication\"}\n",unsigned(s.generation!=0&&(s.state==1||s.state==2)),(unsigned long long)s.generation,(unsigned long long)s.last_sequence,(unsigned long long)s.completed,(unsigned long long)s.images,(unsigned long long)s.blanks,(unsigned long long)s.failed,(unsigned long long)s.host_sequence);
 }
 fprintf(f,"{\"kind\":\"presentation_cuts_closed\",\"capture\":%llu,\"count\":%u,\"loss\":%llu}\n",(unsigned long long)capture,used,(unsigned long long)loss);
}
}
