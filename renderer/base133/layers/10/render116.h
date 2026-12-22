// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "commands116.h"
namespace Blackbox116 {
inline void Rendering(const vk::RenderingInfo& info) {
 if(!Recording())return;
 auto emit=[&](uint64_t op,const vk::RenderingAttachmentInfo& attachment){
  struct P {vk::Rect2D area;uint32_t layers,view_mask;VkRenderingAttachmentInfo attachment;};
  P p{info.renderArea,info.layerCount,info.viewMask,static_cast<VkRenderingAttachmentInfo>(attachment)};
  RecordCommand(op,2,Id(attachment.imageView),2,Id(attachment.resolveImageView),p,(info.pNext||attachment.pNext)?16:0);
 };
 for(uint32_t i=0;i<info.colorAttachmentCount;++i)emit(13,info.pColorAttachments[i]);
 if(info.pDepthAttachment)emit(14,*info.pDepthAttachment);
 if(info.pStencilAttachment)emit(15,*info.pStencilAttachment);
}
}
