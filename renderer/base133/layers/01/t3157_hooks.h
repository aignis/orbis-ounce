// SPDX-License-Identifier: MIT
#pragma once
#include "t3157_accounting.h"
extern "C" {
uint64_t r0x_push(unsigned,unsigned,unsigned,uint64_t,uint64_t,unsigned) noexcept;
void r0x_pop(uint64_t,unsigned,int64_t) noexcept;
void r0x_resume(uint64_t,uint64_t,uint64_t) noexcept;
uint64_t r0x_pause() noexcept;
void r0x_export(const char*,unsigned) noexcept;
int r0x_closed_ok() noexcept;
}
namespace T3157 {
struct Scope {
 uint64_t token{};unsigned emitted{};int64_t result{};
 Scope(unsigned kind,unsigned route=0,unsigned opcode=257,uint64_t capacity=0,uint64_t ticket=0,unsigned dynamic=0):token(r0x_push(kind,route,opcode,capacity,ticket,dynamic)){}
 ~Scope(){if(token)r0x_pop(token,emitted,result);}
 Scope(const Scope&)=delete;Scope& operator=(const Scope&)=delete;
 void Emitted(){emitted=1;}
 void Result(int64_t r){result=r;}
};
}
