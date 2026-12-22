/* SPDX-License-Identifier: MIT */
#pragma once
enum { CAL_VIS_OFF, CAL_VIS_ARMED, CAL_VIS_CAPTURING, CAL_VIS_VALID,
 CAL_VIS_INCOMPLETE, CAL_VIS_IO, CAL_VIS_CONFIG, CAL_VIS_INIT };
static inline unsigned lift_cal_visible_result(int io,int inputs,int clock,int anchors,int identity,unsigned found){
 if(io)return CAL_VIS_IO;
 return inputs&&clock&&anchors&&identity&&(found&63)==63?CAL_VIS_VALID:CAL_VIS_INCOMPLETE;
}
static inline const char *lift_cal_visible_text(unsigned state){
 switch(state){
 case CAL_VIS_OFF:return "CAL: OFF - sin calibration.enable";
 case CAL_VIS_ARMED:return "CAL: ARMADA - marcar tramo [A]";
 case CAL_VIS_CAPTURING:return "CAL: CAPTURANDO - espere";
 case CAL_VIS_VALID:return "CAL: CAPTURADO completo - escena NO acreditada";
 case CAL_VIS_INCOMPLETE:return "CAL: INCOMPLETA - revisar calibration.jsonl";
 case CAL_VIS_IO:return "CAL: ERROR E/S - captura no acreditada";
 case CAL_VIS_CONFIG:return "CAL: ERROR configuracion";
 default:return "CAL: ERROR origen/modo/reloj - captura rechazada";
 }
}
