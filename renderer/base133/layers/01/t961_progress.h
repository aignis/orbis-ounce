#pragma once
#include "t791_prepare.h"
#include <cstring>
namespace T961 {
enum class State { Searching, Preparing, Complete, Partial, Empty, Error };
inline State Classify(const T791::Progress& p,const char* phase) {
 if(!std::strcmp(phase,"identity"))return State::Searching;
 if(!std::strcmp(phase,"pipelines"))return State::Preparing;
 if(p.failed || p.rejected || p.done!=p.total || std::strstr(phase,"failed") ||
    std::strstr(phase,"rejected") || std::strstr(phase,"unavailable"))
  return p.prepared ? State::Partial : State::Error;
 if(!p.total)return State::Empty;
 return p.prepared==p.total ? State::Complete : State::Partial;
}
inline bool Final(State s){return s!=State::Searching && s!=State::Preparing;}
inline void Text(char* out,size_t size,const T791::Progress& p,const char* phase){
 const auto s=Classify(p,phase);
 const char* title=s==State::Searching?"BUSCANDO ENTRADAS":s==State::Preparing?"PREPARANDO CACHE":
  s==State::Complete?"PREPARACION COMPLETA":s==State::Partial?"PREPARACION PARCIAL":
  s==State::Empty?"SIN ENTRADAS":"ERROR DE PREPARACION";
 char count[80]{};
 // No fabricated denominator/percentage while discovering entries.
 if(s!=State::Searching)std::snprintf(count,sizeof count,"ENTRADAS %zu/%zu\n",p.done,p.total);
 std::snprintf(out,size,"%s\n%sPREPARADOS %zu\nRECHAZADOS %zu\nFALLIDOS %zu\n%s",title,count,p.prepared,p.rejected,p.failed,
  Final(s)?"VARIANTES NUEVAS USARAN FALLBACK":"ESPERE ANTES DE INICIAR EL JUEGO");
}
}
