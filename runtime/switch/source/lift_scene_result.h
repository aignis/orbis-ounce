/* SPDX-License-Identifier: MIT */
#pragma once
#include <stdint.h>
typedef struct {int receipt_written,identity_valid,observation_valid,budget_exhausted;unsigned reads,bytes;char reason[64],receipt_reason[64];} LiftSceneResult;
int lift_scene_result(unsigned,LiftSceneResult*);
