// Native C steady-state replacement for _fn_0xf76190 (FBoneAtom compose).
// Eliminates 198 q30/q31 stack spills and scalar lane-shuffle emulation.
// Compiled with -ffp-contract=off to preserve exact IEEE-754 rounding bit-for-bit.

#include <stdint.h>

static inline void copy_32b(uint8_t *dst, const uint8_t *src) {
    uint64_t a0, a1, a2, a3;
    __builtin_memcpy(&a0, src + 0, 8);
    __builtin_memcpy(&a1, src + 8, 8);
    __builtin_memcpy(&a2, src + 16, 8);
    __builtin_memcpy(&a3, src + 24, 8);
    __builtin_memcpy(dst + 0, &a0, 8);
    __builtin_memcpy(dst + 8, &a1, 8);
    __builtin_memcpy(dst + 16, &a2, 8);
    __builtin_memcpy(dst + 24, &a3, 8);
}

static inline void bone_atom_mul_exact(float *out, const float *A, const float *B) {
    const float Ax = A[0], Ay = A[1], Az = A[2], Aw = A[3];
    const float ATx = A[4], ATy = A[5], ATz = A[6], AS = A[7];
    const float Bx = B[0], By = B[1], Bz = B[2], Bw = B[3];
    const float BTx = B[4], BTy = B[5], BTz = B[6], BS = B[7];

    const float t0  = Ay - Az,    t1  = Bw + Bx,    t2  = Bz + Bx,    t3  = Ax + Aw;
    const float t4  = Aw - Ax,    t5  = t1 * t3,    t6  = Az + Ay,    t7  = Bz - Bx;
    const float t8  = Ax - Ay,    t9  = Ax + Ay,    t10 = Aw - Az,    t11 = t7 * t8;
    const float t12 = Az + Aw,    t13 = Bw + By,    t14 = t2 * t9,    t15 = t13 * t10;
    const float t16 = Bw - By,    t17 = t15 + t14,  t18 = t16 * t12,  t19 = t18 + t17;
    const float t20 = t11 + t19,  t21 = t20 * 0.5f, t22 = t5 + t21,   t23 = Bw - Bx;
    const float t24 = t22 - t19;
    const float t25 = t23 * t6,   t26 = Bz + By,    t27 = t4 * t26,   t28 = t25 + t21;
    const float t29 = t27 + t21,  t30 = t28 - t18,  t31 = t29 - t15,  t32 = Bz - By;
    const float t33 = t32 * t0,   t34 = t33 + t21,  t35 = t34 - t14;

    const float t36 = BS * ATy,   t37 = BS * ATz,   t38 = BS * ATx;
    const float t39 = t36 - t37,  t40 = t38 + t36,  t41 = t32 * t39,  t42 = 0.0f - t38;
    const float t43 = t2 * t40,   t44 = 0.0f - t37, t45 = t26 * t42,  t46 = t38 - t36;
    const float t47 = t36 + t37,  t48 = t37 + 0.0f, t49 = t46 * t7,   t50 = t38 + 0.0f;
    const float t51 = t13 * t44,  t52 = t16 * t48,  t53 = t23 * t47,  t54 = t43 + t51;
    const float t55 = t52 + t54,  t56 = t1 * t50,   t57 = t49 + t55,  t58 = 0.5f * t57;
    const float t59 = t53 + t58,  t60 = t56 + t58,  t61 = t59 - t52,  t62 = t45 + t58;
    const float t63 = t58 + t41,  t64 = t60 - t55,  t65 = t62 - t51,  t66 = t63 - t43;

    const float t67 = t66 + t64,  t68 = t66 - t64,  t69 = t23 * t67,  t70 = t65 - t64;
    const float t71 = -Bz,        t72 = t71 - By,   t73 = t72 * t68,  t74 = t65 + t61;
    const float t75 = t65 + t64,  t76 = -Bx,        t77 = t76 - By,   t78 = t1 * t74;
    const float t79 = By - Bx,    t80 = Bz + Bw,    t81 = t77 * t75,  t82 = t61 + t66;
    const float t83 = t66 - t61,  t84 = Bw - Bz,    t85 = t79 * t70,  t86 = t80 * t82;
    const float t87 = t84 * t83,  t88 = t86 + t81,  t89 = t87 + t88,  t90 = t85 + t89;
    const float t91 = 0.5f * t90;
    const float t92 = t69 + t91,  t93 = t92 - t89;
    const float t94 = t73 + t91,  t95 = t94 - t87;
    const float t96 = t78 + t91,  t97 = t96 - t86;

    out[0] = t24;
    out[1] = t30;
    out[2] = t31;
    out[3] = t35;
    out[4] = BTx + t93;
    out[5] = BTy + t95;
    out[6] = BTz + t97;
    out[7] = BS * AS;
}

void fn_0xf76190_native(uint8_t *membase, uint64_t out, uint64_t self,
                        int32_t lod_index, uint64_t extra_req_bones) {
    uint64_t skel = *(const uint64_t *)(membase + self + 0x268u);
    int32_t num_bones = *(const int32_t *)(membase + skel + 0x140u);
    uint64_t lod_models = *(const uint64_t *)(membase + skel + 0x128u);
    uint64_t lod = *(const uint64_t *)(membase + lod_models + (int64_t)lod_index * 8);
    uint64_t parent = *(const uint64_t *)(membase + self + 0x320u);

    const uint64_t lists[2] = { lod + 0x48u, extra_req_bones };
    const int use_parent = (parent != 0u) &&
        (*(const int32_t *)(membase + self + 0x330u) ==
         *(const int32_t *)(membase + skel + 0x0c8u));

    const uint8_t *ident = membase + 0x27524e0u;

    for (int li = 0; li < 2; ++li) {
        uint64_t list = lists[li];
        if (li == 1 && list == 0u) {
            break;
        }
        int32_t list_num = *(const int32_t *)(membase + list + 0x8u);
        uint64_t req_data = *(const uint64_t *)(membase + list);
        for (int64_t j = 0; j < (int64_t)list_num; ++j) {
            uint32_t bone_idx = *(const uint16_t *)(membase + req_data + (uint64_t)j * 2u);
            if (num_bones <= (int32_t)bone_idx) {
                continue;
            }
            uint64_t out_data = *(const uint64_t *)(membase + out);
            uint8_t *dst = membase + out_data + (uint64_t)bone_idx * 32u;
            if (use_parent) {
                uint64_t map_data = *(const uint64_t *)(membase + self + 0x328u);
                int32_t parent_idx = *(const int32_t *)(membase + map_data + (uint64_t)bone_idx * 4u);
                int32_t parent_num = *(const int32_t *)(membase + parent + 0x2d0u);
                if (parent_idx < 0 || parent_num <= parent_idx) {
                    copy_32b(dst, ident);
                    continue;
                }
                uint64_t B_data = *(const uint64_t *)(membase + parent + 0x2c8u);
                uint64_t A_data = *(const uint64_t *)(membase + skel + 0x138u);
                bone_atom_mul_exact((float *)dst,
                                    (const float *)(membase + A_data + (uint64_t)bone_idx * 32u),
                                    (const float *)(membase + B_data + (uint64_t)parent_idx * 32u));
            } else {
                int32_t self_num = *(const int32_t *)(membase + self + 0x2d0u);
                if (self_num <= (int32_t)bone_idx) {
                    copy_32b(dst, ident);
                    continue;
                }
                uint64_t B_data = *(const uint64_t *)(membase + self + 0x2c8u);
                uint64_t A_data = *(const uint64_t *)(membase + skel + 0x138u);
                bone_atom_mul_exact((float *)dst,
                                    (const float *)(membase + A_data + (uint64_t)bone_idx * 32u),
                                    (const float *)(membase + B_data + (uint64_t)bone_idx * 32u));
            }
        }
    }
}
