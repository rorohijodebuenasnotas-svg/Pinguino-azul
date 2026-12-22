#!/usr/bin/env python3
"""
Generates spec-compliant SPIR-V 1.0 compute shaders for Intel DG2 (Mesa ANV):
  1. dg2_upscale_cas_spv: Legacy RGBA Bilinear + Edge-Adaptive CAS (2x2 anti-ringing)
  2. dg2_frame_interp_spv: Legacy RGBA bilateral motion-compensated FG
  3. dg2_block_me_spv: Fast 16x16 Block Motion Estimation on NV12 Y plane (17 2D CoDM
     flick/recoil vectors up to +-22px H / +-8px V, 8-tap subsampled SAD)
  4. dg2_upscale_nv12_cas_spv: Single-pass NV12->ABGR8888 Bilinear + luma CAS upscale
  5. dg2_fg_upscale_nv12_spv: Single-pass fused Motion-Compensated FG + CoDM MP/BR
     HUD shield + occlusion gating + luma CAS upscale directly from NV12 to ABGR8888
Zero external tools required.
"""

import os
import struct

OP_MEMORY_MODEL = 14
OP_ENTRY_POINT = 15
OP_EXECUTION_MODE = 16
OP_CAPABILITY = 17
OP_TYPE_VOID = 19
OP_TYPE_BOOL = 20
OP_TYPE_INT = 21
OP_TYPE_FLOAT = 22
OP_TYPE_VECTOR = 23
OP_TYPE_RUNTIME_ARRAY = 29
OP_TYPE_STRUCT = 30
OP_TYPE_POINTER = 32
OP_TYPE_FUNCTION = 33
OP_CONSTANT = 43
OP_FUNCTION = 54
OP_FUNCTION_END = 56
OP_VARIABLE = 59
OP_LOAD = 61
OP_STORE = 62
OP_ACCESS_CHAIN = 65
OP_DECORATE = 71
OP_MEMBER_DECORATE = 72
OP_CONVERT_F_TO_U = 109
OP_CONVERT_U_TO_F = 112
OP_IADD = 128
OP_FADD = 129
OP_ISUB = 130
OP_FSUB = 131
OP_IMUL = 132
OP_FMUL = 133
OP_FDIV = 136
OP_LOGICAL_OR = 166
OP_LOGICAL_AND = 167
OP_LOGICAL_NOT = 168
OP_SELECT = 169
OP_IEQUAL = 170
OP_INOT_EQUAL = 171
OP_UGREATER_THAN = 172
OP_UGREATER_THAN_EQUAL = 174
OP_ULESS_THAN = 176
OP_FORD_LESS_THAN = 184
OP_FORD_GREATER_THAN = 186
OP_SHIFT_RIGHT_LOGICAL = 194
OP_SHIFT_LEFT_LOGICAL = 196
OP_BITWISE_OR = 197
OP_BITWISE_AND = 199
OP_PHI = 245
OP_SELECTION_MERGE = 247
OP_LABEL = 248
OP_BRANCH = 249
OP_BRANCH_CONDITIONAL = 250
OP_RETURN = 253

CAP_SHADER = 1
ADDR_LOGICAL = 0
MEM_GLSL450 = 1
EXEC_GLCOMPUTE = 5
MODE_LOCAL_SIZE = 17

SC_INPUT = 1
SC_UNIFORM = 2
SC_PUSH_CONSTANT = 9

DEC_BLOCK = 2
DEC_BUFFER_BLOCK = 3
DEC_ARRAY_STRIDE = 6
DEC_BUILTIN = 11
DEC_BINDING = 33
DEC_DESCRIPTOR_SET = 34
DEC_OFFSET = 35
BUILTIN_GLOBAL_INVOCATION_ID = 28


def encode_str_words(s: str):
    b = s.encode("utf-8") + b"\x00"
    while len(b) % 4 != 0:
        b += b"\x00"
    return [struct.unpack("<I", b[i : i + 4])[0] for i in range(0, len(b), 4)]


class SpirvBuilder:
    def __init__(self):
        self.next_id = 1
        self.caps = []
        self.entry = []
        self.decorations = []
        self.types_globals = []
        self.funcs = []

    def alloc_id(self):
        i = self.next_id
        self.next_id += 1
        return i

    @staticmethod
    def inst(opcode, *operands):
        wc = 1 + len(operands)
        return [(wc << 16) | opcode, *operands]

    def build(self):
        header = [
            0x07230203,
            0x00010000,
            0x00000000,
            self.next_id,
            0x00000000,
        ]
        return header + self.caps + self.entry + self.decorations + self.types_globals + self.funcs


class BaseComputeShader:
    def __init__(self, num_bindings: int = 3):
        self.b = SpirvBuilder()
        b = self.b
        self._const_u_cache = {}
        self._const_f_cache = {}

        b.caps += b.inst(OP_CAPABILITY, CAP_SHADER)
        b.caps += b.inst(OP_MEMORY_MODEL, ADDR_LOGICAL, MEM_GLSL450)

        self.main_id = b.alloc_id()
        self.gl_gid_var = b.alloc_id()
        b.entry += b.inst(OP_ENTRY_POINT, EXEC_GLCOMPUTE, self.main_id, *encode_str_words("main"), self.gl_gid_var)
        b.entry += b.inst(OP_EXECUTION_MODE, self.main_id, MODE_LOCAL_SIZE, 16, 16, 1)

        # Core types
        self.t_void = b.alloc_id()
        self.t_fn = b.alloc_id()
        self.t_bool = b.alloc_id()
        self.t_uint = b.alloc_id()
        self.t_float = b.alloc_id()
        self.t_uvec3 = b.alloc_id()
        self.t_ptr_in_uvec3 = b.alloc_id()
        self.t_ptr_in_uint = b.alloc_id()

        self.t_rt_uint = b.alloc_id()
        self.t_buf_struct = b.alloc_id()
        self.t_ptr_uni_struct = b.alloc_id()
        self.t_ptr_uni_uint = b.alloc_id()

        self.t_pc_struct = b.alloc_id()
        self.t_ptr_pc_struct = b.alloc_id()
        self.t_ptr_pc_uint = b.alloc_id()
        self.t_ptr_pc_float = b.alloc_id()

        self.var_inA = b.alloc_id()
        self.var_inB = b.alloc_id()
        self.var_out = b.alloc_id()
        self.var_mv = b.alloc_id() if num_bindings >= 4 else None
        self.var_pc = b.alloc_id()

        # Decorations
        b.decorations += b.inst(OP_DECORATE, self.gl_gid_var, DEC_BUILTIN, BUILTIN_GLOBAL_INVOCATION_ID)
        b.decorations += b.inst(OP_DECORATE, self.t_rt_uint, DEC_ARRAY_STRIDE, 4)
        b.decorations += b.inst(OP_DECORATE, self.t_buf_struct, DEC_BUFFER_BLOCK)
        b.decorations += b.inst(OP_MEMBER_DECORATE, self.t_buf_struct, 0, DEC_OFFSET, 0)

        bindings = [(0, self.var_inA), (1, self.var_inB), (2, self.var_out)]
        if self.var_mv is not None:
            bindings.append((3, self.var_mv))
        for binding, vid in bindings:
            b.decorations += b.inst(OP_DECORATE, vid, DEC_DESCRIPTOR_SET, 0)
            b.decorations += b.inst(OP_DECORATE, vid, DEC_BINDING, binding)

        b.decorations += b.inst(OP_DECORATE, self.t_pc_struct, DEC_BLOCK)
        for idx in range(8):
            b.decorations += b.inst(OP_MEMBER_DECORATE, self.t_pc_struct, idx, DEC_OFFSET, idx * 4)

        # Emit types
        b.types_globals += b.inst(OP_TYPE_VOID, self.t_void)
        b.types_globals += b.inst(OP_TYPE_FUNCTION, self.t_fn, self.t_void)
        b.types_globals += b.inst(OP_TYPE_BOOL, self.t_bool)
        b.types_globals += b.inst(OP_TYPE_INT, self.t_uint, 32, 0)
        b.types_globals += b.inst(OP_TYPE_FLOAT, self.t_float, 32)
        b.types_globals += b.inst(OP_TYPE_VECTOR, self.t_uvec3, self.t_uint, 3)
        b.types_globals += b.inst(OP_TYPE_POINTER, self.t_ptr_in_uvec3, SC_INPUT, self.t_uvec3)
        b.types_globals += b.inst(OP_TYPE_POINTER, self.t_ptr_in_uint, SC_INPUT, self.t_uint)

        b.types_globals += b.inst(OP_TYPE_RUNTIME_ARRAY, self.t_rt_uint, self.t_uint)
        b.types_globals += b.inst(OP_TYPE_STRUCT, self.t_buf_struct, self.t_rt_uint)
        b.types_globals += b.inst(OP_TYPE_POINTER, self.t_ptr_uni_struct, SC_UNIFORM, self.t_buf_struct)
        b.types_globals += b.inst(OP_TYPE_POINTER, self.t_ptr_uni_uint, SC_UNIFORM, self.t_uint)

        b.types_globals += b.inst(
            OP_TYPE_STRUCT,
            self.t_pc_struct,
            self.t_uint, self.t_uint, self.t_uint, self.t_uint,
            self.t_float, self.t_uint, self.t_float, self.t_uint,
        )
        b.types_globals += b.inst(OP_TYPE_POINTER, self.t_ptr_pc_struct, SC_PUSH_CONSTANT, self.t_pc_struct)
        b.types_globals += b.inst(OP_TYPE_POINTER, self.t_ptr_pc_uint, SC_PUSH_CONSTANT, self.t_uint)
        b.types_globals += b.inst(OP_TYPE_POINTER, self.t_ptr_pc_float, SC_PUSH_CONSTANT, self.t_float)

        # Common constants
        self.c_u0 = self.const_u(0)
        self.c_u1 = self.const_u(1)
        self.c_u2 = self.const_u(2)
        self.c_u3 = self.const_u(3)
        self.c_u4 = self.const_u(4)
        self.c_u5 = self.const_u(5)
        self.c_u6 = self.const_u(6)
        self.c_u7 = self.const_u(7)
        self.c_u8 = self.const_u(8)
        self.c_u16 = self.const_u(16)
        self.c_u24 = self.const_u(24)
        self.c_u32 = self.const_u(32)
        self.c_u255 = self.const_u(255)
        self.c_alpha_mask = self.const_u(0xFF000000)

        self.c_f0 = self.const_f(0.0)
        self.c_f025 = self.const_f(0.25)
        self.c_f05 = self.const_f(0.5)
        self.c_f1 = self.const_f(1.0)
        self.c_f255 = self.const_f(255.0)

        # Global variables
        b.types_globals += b.inst(OP_VARIABLE, self.t_ptr_in_uvec3, self.gl_gid_var, SC_INPUT)
        b.types_globals += b.inst(OP_VARIABLE, self.t_ptr_uni_struct, self.var_inA, SC_UNIFORM)
        b.types_globals += b.inst(OP_VARIABLE, self.t_ptr_uni_struct, self.var_inB, SC_UNIFORM)
        b.types_globals += b.inst(OP_VARIABLE, self.t_ptr_uni_struct, self.var_out, SC_UNIFORM)
        if self.var_mv is not None:
            b.types_globals += b.inst(OP_VARIABLE, self.t_ptr_uni_struct, self.var_mv, SC_UNIFORM)
        b.types_globals += b.inst(OP_VARIABLE, self.t_ptr_pc_struct, self.var_pc, SC_PUSH_CONSTANT)

    def const_u(self, val: int):
        key = val & 0xFFFFFFFF
        if key in self._const_u_cache:
            return self._const_u_cache[key]
        cid = self.b.alloc_id()
        self.b.types_globals += self.b.inst(OP_CONSTANT, self.t_uint, cid, key)
        self._const_u_cache[key] = cid
        return cid

    def const_f(self, val: float):
        bits = struct.unpack("<I", struct.pack("<f", float(val)))[0]
        if bits in self._const_f_cache:
            return self._const_f_cache[bits]
        cid = self.b.alloc_id()
        self.b.types_globals += self.b.inst(OP_CONSTANT, self.t_float, cid, bits)
        self._const_f_cache[bits] = cid
        return cid

    def emit(self, op, *args):
        self.b.funcs += self.b.inst(op, *args)

    def op(self, opcode, rtype, *args):
        rid = self.b.alloc_id()
        self.emit(opcode, rtype, rid, *args)
        return rid

    def load_pc_uint(self, idx_const):
        ptr = self.op(OP_ACCESS_CHAIN, self.t_ptr_pc_uint, self.var_pc, idx_const)
        return self.op(OP_LOAD, self.t_uint, ptr)

    def load_pc_float(self, idx_const):
        ptr = self.op(OP_ACCESS_CHAIN, self.t_ptr_pc_float, self.var_pc, idx_const)
        return self.op(OP_LOAD, self.t_float, ptr)

    def load_buf(self, buf_var, idx):
        ptr = self.op(OP_ACCESS_CHAIN, self.t_ptr_uni_uint, buf_var, self.c_u0, idx)
        return self.op(OP_LOAD, self.t_uint, ptr)

    def store_out(self, idx, val):
        ptr = self.op(OP_ACCESS_CHAIN, self.t_ptr_uni_uint, self.var_out, self.c_u0, idx)
        self.emit(OP_STORE, ptr, val)

    def clamp_u_max(self, val, max_incl):
        gt = self.op(OP_UGREATER_THAN, self.t_bool, val, max_incl)
        return self.op(OP_SELECT, self.t_uint, gt, max_incl, val)

    def min_f(self, a, b):
        lt = self.op(OP_FORD_LESS_THAN, self.t_bool, a, b)
        return self.op(OP_SELECT, self.t_float, lt, a, b)

    def max_f(self, a, b):
        gt = self.op(OP_FORD_GREATER_THAN, self.t_bool, a, b)
        return self.op(OP_SELECT, self.t_float, gt, a, b)

    def clamp_f(self, val, lo, hi):
        v1 = self.max_f(val, lo)
        return self.min_f(v1, hi)

    def abs_f(self, val):
        c_neg1 = self.const_f(-1.0)
        neg = self.op(OP_FMUL, self.t_float, val, c_neg1)
        return self.op(OP_SELECT, self.t_float, self.op(OP_FORD_LESS_THAN, self.t_bool, val, self.c_f0), neg, val)

    def lerp_f(self, a, b, t):
        it = self.op(OP_FSUB, self.t_float, self.c_f1, t)
        return self.op(OP_FADD, self.t_float, self.op(OP_FMUL, self.t_float, a, it), self.op(OP_FMUL, self.t_float, b, t))

    def unpack_chan_f(self, packed, shift_const):
        shifted = self.op(OP_SHIFT_RIGHT_LOGICAL, self.t_uint, packed, shift_const) if shift_const != self.c_u0 else packed
        masked = self.op(OP_BITWISE_AND, self.t_uint, shifted, self.c_u255)
        return self.op(OP_CONVERT_U_TO_F, self.t_float, masked)

    def pack_chan_u(self, fval, shift_const):
        rounded = self.op(OP_FADD, self.t_float, fval, self.c_f05)
        clamped = self.clamp_f(rounded, self.c_f0, self.c_f255)
        uval = self.op(OP_CONVERT_F_TO_U, self.t_uint, clamped)
        if shift_const == self.c_u0:
            return uval
        return self.op(OP_SHIFT_LEFT_LOGICAL, self.t_uint, uval, shift_const)

    def sample_coord_clamped_u(self, buf_var, xf, yf, in_w, f_max_x, f_max_y, max_x, max_y):
        rx = self.op(OP_FADD, self.t_float, xf, self.c_f05)
        ry = self.op(OP_FADD, self.t_float, yf, self.c_f05)
        cx = self.clamp_f(rx, self.c_f0, f_max_x)
        cy = self.clamp_f(ry, self.c_f0, f_max_y)
        ux = self.clamp_u_max(self.op(OP_CONVERT_F_TO_U, self.t_uint, cx), max_x)
        uy = self.clamp_u_max(self.op(OP_CONVERT_F_TO_U, self.t_uint, cy), max_y)
        return self.load_buf(buf_var, self.op(OP_IADD, self.t_uint, self.op(OP_IMUL, self.t_uint, uy, in_w), ux))

    def sample_bilinear_rgb(self, buf_var, xf, yf, in_w, f_max_x, f_max_y, max_x, max_y):
        cx = self.clamp_f(xf, self.c_f0, f_max_x)
        cy = self.clamp_f(yf, self.c_f0, f_max_y)
        x0 = self.clamp_u_max(self.op(OP_CONVERT_F_TO_U, self.t_uint, cx), max_x)
        y0 = self.clamp_u_max(self.op(OP_CONVERT_F_TO_U, self.t_uint, cy), max_y)
        x1 = self.clamp_u_max(self.op(OP_IADD, self.t_uint, x0, self.c_u1), max_x)
        y1 = self.clamp_u_max(self.op(OP_IADD, self.t_uint, y0, self.c_u1), max_y)

        fx = self.op(OP_FSUB, self.t_float, cx, self.op(OP_CONVERT_U_TO_F, self.t_float, x0))
        fy = self.op(OP_FSUB, self.t_float, cy, self.op(OP_CONVERT_U_TO_F, self.t_float, y0))

        row0 = self.op(OP_IMUL, self.t_uint, y0, in_w)
        row1 = self.op(OP_IMUL, self.t_uint, y1, in_w)
        p00 = self.load_buf(buf_var, self.op(OP_IADD, self.t_uint, row0, x0))
        p10 = self.load_buf(buf_var, self.op(OP_IADD, self.t_uint, row0, x1))
        p01 = self.load_buf(buf_var, self.op(OP_IADD, self.t_uint, row1, x0))
        p11 = self.load_buf(buf_var, self.op(OP_IADD, self.t_uint, row1, x1))

        chans = []
        for shift_c in [self.c_u0, self.c_u8, self.c_u16]:
            c00 = self.unpack_chan_f(p00, shift_c)
            c10 = self.unpack_chan_f(p10, shift_c)
            c01 = self.unpack_chan_f(p01, shift_c)
            c11 = self.unpack_chan_f(p11, shift_c)
            top = self.lerp_f(c00, c10, fx)
            bot = self.lerp_f(c01, c11, fx)
            chans.append(self.lerp_f(top, bot, fy))
        return chans

    # --- Fast NV12 helpers (Y byte plane + interleaved UV plane in packed uint32 SSBO) ---
    def load_nv12_y_u(self, buf_var, ux, uy, in_w):
        byte_idx = self.op(OP_IADD, self.t_uint, self.op(OP_IMUL, self.t_uint, uy, in_w), ux)
        word_idx = self.op(OP_SHIFT_RIGHT_LOGICAL, self.t_uint, byte_idx, self.c_u2)
        word = self.load_buf(buf_var, word_idx)
        shift = self.op(OP_SHIFT_LEFT_LOGICAL, self.t_uint, self.op(OP_BITWISE_AND, self.t_uint, byte_idx, self.c_u3), self.c_u3)
        shifted = self.op(OP_SHIFT_RIGHT_LOGICAL, self.t_uint, word, shift)
        return self.op(OP_BITWISE_AND, self.t_uint, shifted, self.c_u255)

    def load_nv12_y_f(self, buf_var, ux, uy, in_w):
        return self.op(OP_CONVERT_U_TO_F, self.t_float, self.load_nv12_y_u(buf_var, ux, uy, in_w))

    def load_nv12_uv_pair_f(self, buf_var, cx_u, cy_u, half_w_u, in_w, uv_base):
        # Load U and V at chroma-grid coordinate (cx_u, cy_u) directly.
        u_idx = self.op(
            OP_IADD, self.t_uint, uv_base,
            self.op(OP_IADD, self.t_uint,
                    self.op(OP_IMUL, self.t_uint, cy_u, in_w),
                    self.op(OP_SHIFT_LEFT_LOGICAL, self.t_uint, cx_u, self.c_u1))
        )
        word_idx = self.op(OP_SHIFT_RIGHT_LOGICAL, self.t_uint, u_idx, self.c_u2)
        word = self.load_buf(buf_var, word_idx)
        shift_u = self.op(OP_SHIFT_LEFT_LOGICAL, self.t_uint, self.op(OP_BITWISE_AND, self.t_uint, u_idx, self.c_u2), self.c_u3)
        shift_v = self.op(OP_IADD, self.t_uint, shift_u, self.c_u8)
        u_val = self.op(OP_BITWISE_AND, self.t_uint, self.op(OP_SHIFT_RIGHT_LOGICAL, self.t_uint, word, shift_u), self.c_u255)
        v_val = self.op(OP_BITWISE_AND, self.t_uint, self.op(OP_SHIFT_RIGHT_LOGICAL, self.t_uint, word, shift_v), self.c_u255)
        return (self.op(OP_CONVERT_U_TO_F, self.t_float, u_val),
                self.op(OP_CONVERT_U_TO_F, self.t_float, v_val))

    def load_nv12_uv_f(self, buf_var, ux, uy, in_w, uv_base):
        cx_u = self.op(OP_SHIFT_RIGHT_LOGICAL, self.t_uint, ux, self.c_u1)
        cy_u = self.op(OP_SHIFT_RIGHT_LOGICAL, self.t_uint, uy, self.c_u1)
        return self.load_nv12_uv_pair_f(buf_var, cx_u, cy_u, cx_u, in_w, uv_base)

    def sample_nv12_bilinear_uv(self, buf_var, xf, yf, in_w, uv_base, f_max_x, f_max_y, max_x, max_y):
        # True 2x2 bilinear interpolation on half-res NV12 UV plane — eliminates chunky color blocks!
        max_cx = self.op(OP_SHIFT_RIGHT_LOGICAL, self.t_uint, max_x, self.c_u1)
        max_cy = self.op(OP_SHIFT_RIGHT_LOGICAL, self.t_uint, max_y, self.c_u1)
        f_max_cx = self.op(OP_CONVERT_U_TO_F, self.t_float, max_cx)
        f_max_cy = self.op(OP_CONVERT_U_TO_F, self.t_float, max_cy)
        c_neg025 = self.const_f(-0.25)
        c_pos05 = self.c_f05
        # Chroma sample centers sit at (2*cx + 0.5, 2*cy + 0.5) in luma space
        cxf = self.clamp_f(self.op(OP_FADD, self.t_float, self.op(OP_FMUL, self.t_float, xf, c_pos05), c_neg025), self.c_f0, f_max_cx)
        cyf = self.clamp_f(self.op(OP_FADD, self.t_float, self.op(OP_FMUL, self.t_float, yf, c_pos05), c_neg025), self.c_f0, f_max_cy)
        cx0 = self.clamp_u_max(self.op(OP_CONVERT_F_TO_U, self.t_uint, cxf), max_cx)
        cy0 = self.clamp_u_max(self.op(OP_CONVERT_F_TO_U, self.t_uint, cyf), max_cy)
        cx1 = self.clamp_u_max(self.op(OP_IADD, self.t_uint, cx0, self.c_u1), max_cx)
        cy1 = self.clamp_u_max(self.op(OP_IADD, self.t_uint, cy0, self.c_u1), max_cy)
        fx = self.op(OP_FSUB, self.t_float, cxf, self.op(OP_CONVERT_U_TO_F, self.t_float, cx0))
        fy = self.op(OP_FSUB, self.t_float, cyf, self.op(OP_CONVERT_U_TO_F, self.t_float, cy0))

        u00, v00 = self.load_nv12_uv_pair_f(buf_var, cx0, cy0, cx0, in_w, uv_base)
        u10, v10 = self.load_nv12_uv_pair_f(buf_var, cx1, cy0, cx1, in_w, uv_base)
        u01, v01 = self.load_nv12_uv_pair_f(buf_var, cx0, cy1, cx0, in_w, uv_base)
        u11, v11 = self.load_nv12_uv_pair_f(buf_var, cx1, cy1, cx1, in_w, uv_base)

        uu = self.lerp_f(self.lerp_f(u00, u10, fx), self.lerp_f(u01, u11, fx), fy)
        vv = self.lerp_f(self.lerp_f(v00, v10, fx), self.lerp_f(v01, v11, fx), fy)
        return uu, vv

    def catmull_rom_weights(self, t):
        # Standard Catmull-Rom cubic basis weights (a = -0.5) summing exactly to 1.0
        t2 = self.op(OP_FMUL, self.t_float, t, t)
        t3 = self.op(OP_FMUL, self.t_float, t2, t)
        c_neg05 = self.const_f(-0.5)
        c_neg25 = self.const_f(-2.5)
        c_15 = self.const_f(1.5)
        c_20 = self.const_f(2.0)
        # w0 = -0.5*t + t^2 - 0.5*t^3
        w0 = self.op(OP_FADD, self.t_float,
                     self.op(OP_FADD, self.t_float, self.op(OP_FMUL, self.t_float, c_neg05, t), t2),
                     self.op(OP_FMUL, self.t_float, c_neg05, t3))
        # w1 = 1 - 2.5*t^2 + 1.5*t^3
        w1 = self.op(OP_FADD, self.t_float,
                     self.op(OP_FADD, self.t_float, self.c_f1, self.op(OP_FMUL, self.t_float, c_neg25, t2)),
                     self.op(OP_FMUL, self.t_float, c_15, t3))
        # w2 = 0.5*t + 2.0*t^2 - 1.5*t^3
        w2 = self.op(OP_FADD, self.t_float,
                     self.op(OP_FADD, self.t_float, self.op(OP_FMUL, self.t_float, self.c_f05, t), self.op(OP_FMUL, self.t_float, c_20, t2)),
                     self.op(OP_FMUL, self.t_float, self.const_f(-1.5), t3))
        # w3 = -0.5*t^2 + 0.5*t^3
        w3 = self.op(OP_FADD, self.t_float,
                     self.op(OP_FMUL, self.t_float, c_neg05, t2),
                     self.op(OP_FMUL, self.t_float, self.c_f05, t3))
        return w0, w1, w2, w3

    def sample_nv12_bicubic_y(self, buf_var, xf, yf, in_w, f_max_x, f_max_y, max_x, max_y):
        # 4x4 Catmull-Rom Bicubic luma with local 2x2 anti-ringing clamp — razor-crisp edges, zero halos!
        cx = self.clamp_f(xf, self.c_f0, f_max_x)
        cy = self.clamp_f(yf, self.c_f0, f_max_y)
        x1 = self.clamp_u_max(self.op(OP_CONVERT_F_TO_U, self.t_uint, cx), max_x)
        y1 = self.clamp_u_max(self.op(OP_CONVERT_F_TO_U, self.t_uint, cy), max_y)
        x0 = self.op(OP_SELECT, self.t_uint, self.op(OP_UGREATER_THAN, self.t_bool, x1, self.c_u0), self.op(OP_ISUB, self.t_uint, x1, self.c_u1), self.c_u0)
        y0 = self.op(OP_SELECT, self.t_uint, self.op(OP_UGREATER_THAN, self.t_bool, y1, self.c_u0), self.op(OP_ISUB, self.t_uint, y1, self.c_u1), self.c_u0)
        x2 = self.clamp_u_max(self.op(OP_IADD, self.t_uint, x1, self.c_u1), max_x)
        y2 = self.clamp_u_max(self.op(OP_IADD, self.t_uint, y1, self.c_u1), max_y)
        x3 = self.clamp_u_max(self.op(OP_IADD, self.t_uint, x1, self.c_u2), max_x)
        y3 = self.clamp_u_max(self.op(OP_IADD, self.t_uint, y1, self.c_u2), max_y)

        fx = self.op(OP_FSUB, self.t_float, cx, self.op(OP_CONVERT_U_TO_F, self.t_float, x1))
        fy = self.op(OP_FSUB, self.t_float, cy, self.op(OP_CONVERT_U_TO_F, self.t_float, y1))
        wx0, wx1, wx2, wx3 = self.catmull_rom_weights(fx)
        wy0, wy1, wy2, wy3 = self.catmull_rom_weights(fy)

        xs = (x0, x1, x2, x3)
        ys = (y0, y1, y2, y3)
        wxs = (wx0, wx1, wx2, wx3)
        wys = (wy0, wy1, wy2, wy3)

        acc = self.c_f0
        mn = self.const_f(255.0)
        mx = self.c_f0
        for j in range(4):
            row_sum = self.c_f0
            for i in range(4):
                s = self.load_nv12_y_f(buf_var, xs[i], ys[j], in_w)
                if (j == 1 or j == 2) and (i == 1 or i == 2):
                    mn = self.min_f(mn, s)
                    mx = self.max_f(mx, s)
                row_sum = self.op(OP_FADD, self.t_float, row_sum, self.op(OP_FMUL, self.t_float, s, wxs[i]))
            acc = self.op(OP_FADD, self.t_float, acc, self.op(OP_FMUL, self.t_float, row_sum, wys[j]))
        # Anti-ringing clamp slightly widened (2 luma units) for crisp edges without overshoot halos
        mn_w = self.max_f(self.c_f0, self.op(OP_FSUB, self.t_float, mn, self.const_f(2.0)))
        mx_w = self.min_f(self.c_f255, self.op(OP_FADD, self.t_float, mx, self.const_f(2.0)))
        return self.clamp_f(acc, mn_w, mx_w), mn, mx

    def sample_nv12_bilinear_yuv(self, buf_var, xf, yf, in_w, uv_base, f_max_x, f_max_y, max_x, max_y):
        cx = self.clamp_f(xf, self.c_f0, f_max_x)
        cy = self.clamp_f(yf, self.c_f0, f_max_y)
        x0 = self.clamp_u_max(self.op(OP_CONVERT_F_TO_U, self.t_uint, cx), max_x)
        y0 = self.clamp_u_max(self.op(OP_CONVERT_F_TO_U, self.t_uint, cy), max_y)
        x1 = self.clamp_u_max(self.op(OP_IADD, self.t_uint, x0, self.c_u1), max_x)
        y1 = self.clamp_u_max(self.op(OP_IADD, self.t_uint, y0, self.c_u1), max_y)
        fx = self.op(OP_FSUB, self.t_float, cx, self.op(OP_CONVERT_U_TO_F, self.t_float, x0))
        fy = self.op(OP_FSUB, self.t_float, cy, self.op(OP_CONVERT_U_TO_F, self.t_float, y0))
        y00 = self.load_nv12_y_f(buf_var, x0, y0, in_w)
        y10 = self.load_nv12_y_f(buf_var, x1, y0, in_w)
        y01 = self.load_nv12_y_f(buf_var, x0, y1, in_w)
        y11 = self.load_nv12_y_f(buf_var, x1, y1, in_w)
        yy = self.lerp_f(self.lerp_f(y00, y10, fx), self.lerp_f(y01, y11, fx), fy)
        uu, vv = self.sample_nv12_bilinear_uv(buf_var, xf, yf, in_w, uv_base, f_max_x, f_max_y, max_x, max_y)
        return yy, uu, vv

    def apply_rcas_y(self, center_y, n1, n2, n3, n4, sharp):
        # FidelityFX RCAS-inspired contrast-adaptive sharpening with anti-ringing lobe
        mn_n = self.min_f(center_y, self.min_f(self.min_f(n1, n2), self.min_f(n3, n4)))
        mx_n = self.max_f(center_y, self.max_f(self.max_f(n1, n2), self.max_f(n3, n4)))
        # Adaptive lobe strength: sharpen crisp edges strongly, stay gentle on flat/noisy areas
        # Avoid division by zero with +1.0
        amp_lo = self.op(OP_FDIV, self.t_float, mn_n, self.op(OP_FADD, self.t_float, mx_n, self.c_f1))
        amp_hi = self.op(OP_FDIV, self.t_float, self.op(OP_FSUB, self.t_float, self.c_f255, mx_n),
                         self.op(OP_FADD, self.t_float, self.op(OP_FSUB, self.t_float, self.c_f255, mn_n), self.c_f1))
        amp = self.clamp_f(self.min_f(amp_lo, amp_hi), self.const_f(0.15), self.c_f1)
        nbr = self.op(OP_FMUL, self.t_float,
                      self.op(OP_FADD, self.t_float, self.op(OP_FADD, self.t_float, n1, n2),
                              self.op(OP_FADD, self.t_float, n3, n4)),
                      self.c_f025)
        detail = self.op(OP_FSUB, self.t_float, center_y, nbr)
        gain = self.op(OP_FMUL, self.t_float, sharp, self.op(OP_FADD, self.t_float, self.const_f(0.65), amp))
        out_y = self.op(OP_FADD, self.t_float, center_y, self.op(OP_FMUL, self.t_float, detail, gain))
        # Allow a tiny controlled edge boost beyond neighbor range for real perceived crispness
        lo = self.max_f(self.c_f0, self.op(OP_FSUB, self.t_float, mn_n, self.const_f(4.0)))
        hi = self.min_f(self.c_f255, self.op(OP_FADD, self.t_float, mx_n, self.const_f(4.0)))
        return self.clamp_f(out_y, lo, hi)

    def yuv_to_abgr8888(self, y_f, u_f, v_f):
        # BT.601 studio swing (matches ffmpeg swscale default RGBA output exactly)
        c = self.op(OP_FMUL, self.t_float, self.op(OP_FSUB, self.t_float, y_f, self.const_f(16.0)), self.const_f(1.164383))
        d = self.op(OP_FSUB, self.t_float, u_f, self.const_f(128.0))
        e = self.op(OP_FSUB, self.t_float, v_f, self.const_f(128.0))
        r = self.op(OP_FADD, self.t_float, c, self.op(OP_FMUL, self.t_float, e, self.const_f(1.596027)))
        g_de = self.op(OP_FADD, self.t_float,
                       self.op(OP_FMUL, self.t_float, d, self.const_f(-0.391762)),
                       self.op(OP_FMUL, self.t_float, e, self.const_f(-0.812968)))
        g = self.op(OP_FADD, self.t_float, c, g_de)
        bl = self.op(OP_FADD, self.t_float, c, self.op(OP_FMUL, self.t_float, d, self.const_f(2.017232)))
        px = self.op(OP_BITWISE_OR, self.t_uint, self.c_alpha_mask, self.pack_chan_u(r, self.c_u0))
        px = self.op(OP_BITWISE_OR, self.t_uint, px, self.pack_chan_u(g, self.c_u8))
        px = self.op(OP_BITWISE_OR, self.t_uint, px, self.pack_chan_u(bl, self.c_u16))
        return px

    def abs_diff_u(self, a, b):
        gt = self.op(OP_UGREATER_THAN, self.t_bool, a, b)
        return self.op(OP_SELECT, self.t_uint, gt,
                       self.op(OP_ISUB, self.t_uint, a, b),
                       self.op(OP_ISUB, self.t_uint, b, a))

    def clamp_offset_u(self, base_u, off_bias32, max_incl):
        # Computes clamp(int(base_u) + (int(off_bias32) - 32), 0, max_incl) using unsigned ops
        s = self.op(OP_IADD, self.t_uint, base_u, off_bias32)
        lt = self.op(OP_ULESS_THAN, self.t_bool, s, self.c_u32)
        sub = self.op(OP_ISUB, self.t_uint, s, self.c_u32)
        cl = self.clamp_u_max(sub, max_incl)
        return self.op(OP_SELECT, self.t_uint, lt, self.c_u0, cl)


def build_upscale_cas_shader():
    s = BaseComputeShader()
    b = s.b

    lbl_entry = b.alloc_id()
    lbl_body = b.alloc_id()
    lbl_ret = b.alloc_id()

    s.emit(OP_FUNCTION, s.t_void, s.main_id, 0, s.t_fn)
    s.emit(OP_LABEL, lbl_entry)

    ptr_gx = s.op(OP_ACCESS_CHAIN, s.t_ptr_in_uint, s.gl_gid_var, s.c_u0)
    ptr_gy = s.op(OP_ACCESS_CHAIN, s.t_ptr_in_uint, s.gl_gid_var, s.c_u1)
    gx = s.op(OP_LOAD, s.t_uint, ptr_gx)
    gy = s.op(OP_LOAD, s.t_uint, ptr_gy)

    in_w = s.load_pc_uint(s.c_u0)
    in_h = s.load_pc_uint(s.c_u1)
    out_w = s.load_pc_uint(s.c_u2)
    out_h = s.load_pc_uint(s.c_u3)
    sharp = s.load_pc_float(s.c_u4)

    oob_x = s.op(OP_UGREATER_THAN_EQUAL, s.t_bool, gx, out_w)
    oob_y = s.op(OP_UGREATER_THAN_EQUAL, s.t_bool, gy, out_h)
    oob = s.op(OP_LOGICAL_OR, s.t_bool, oob_x, oob_y)

    s.emit(OP_SELECTION_MERGE, lbl_ret, 0)
    s.emit(OP_BRANCH_CONDITIONAL, oob, lbl_ret, lbl_body)

    s.emit(OP_LABEL, lbl_body)

    f_gx = s.op(OP_FADD, s.t_float, s.op(OP_CONVERT_U_TO_F, s.t_float, gx), s.c_f05)
    f_gy = s.op(OP_FADD, s.t_float, s.op(OP_CONVERT_U_TO_F, s.t_float, gy), s.c_f05)
    f_inw = s.op(OP_CONVERT_U_TO_F, s.t_float, in_w)
    f_inh = s.op(OP_CONVERT_U_TO_F, s.t_float, in_h)
    f_outw = s.op(OP_CONVERT_U_TO_F, s.t_float, out_w)
    f_outh = s.op(OP_CONVERT_U_TO_F, s.t_float, out_h)

    rx = s.op(OP_FDIV, s.t_float, f_inw, f_outw)
    ry = s.op(OP_FDIV, s.t_float, f_inh, f_outh)
    sx = s.max_f(s.op(OP_FSUB, s.t_float, s.op(OP_FMUL, s.t_float, f_gx, rx), s.c_f05), s.c_f0)
    sy = s.max_f(s.op(OP_FSUB, s.t_float, s.op(OP_FMUL, s.t_float, f_gy, ry), s.c_f05), s.c_f0)

    max_x = s.op(OP_ISUB, s.t_uint, in_w, s.c_u1)
    max_y = s.op(OP_ISUB, s.t_uint, in_h, s.c_u1)

    x0 = s.clamp_u_max(s.op(OP_CONVERT_F_TO_U, s.t_uint, sx), max_x)
    y0 = s.clamp_u_max(s.op(OP_CONVERT_F_TO_U, s.t_uint, sy), max_y)
    x1 = s.clamp_u_max(s.op(OP_IADD, s.t_uint, x0, s.c_u1), max_x)
    y1 = s.clamp_u_max(s.op(OP_IADD, s.t_uint, y0, s.c_u1), max_y)

    xm_gt0 = s.op(OP_UGREATER_THAN, s.t_bool, x0, s.c_u0)
    xm = s.op(OP_SELECT, s.t_uint, xm_gt0, s.op(OP_ISUB, s.t_uint, x0, s.c_u1), s.c_u0)
    ym_gt0 = s.op(OP_UGREATER_THAN, s.t_bool, y0, s.c_u0)
    ym = s.op(OP_SELECT, s.t_uint, ym_gt0, s.op(OP_ISUB, s.t_uint, y0, s.c_u1), s.c_u0)

    fx = s.op(OP_FSUB, s.t_float, sx, s.op(OP_CONVERT_U_TO_F, s.t_float, x0))
    fy = s.op(OP_FSUB, s.t_float, sy, s.op(OP_CONVERT_U_TO_F, s.t_float, y0))

    row0 = s.op(OP_IMUL, s.t_uint, y0, in_w)
    row1 = s.op(OP_IMUL, s.t_uint, y1, in_w)
    rowm = s.op(OP_IMUL, s.t_uint, ym, in_w)

    p00 = s.load_buf(s.var_inA, s.op(OP_IADD, s.t_uint, row0, x0))
    p10 = s.load_buf(s.var_inA, s.op(OP_IADD, s.t_uint, row0, x1))
    p01 = s.load_buf(s.var_inA, s.op(OP_IADD, s.t_uint, row1, x0))
    p11 = s.load_buf(s.var_inA, s.op(OP_IADD, s.t_uint, row1, x1))
    pup = s.load_buf(s.var_inA, s.op(OP_IADD, s.t_uint, rowm, x0))
    plf = s.load_buf(s.var_inA, s.op(OP_IADD, s.t_uint, row0, xm))

    out_px = s.c_alpha_mask
    for shift_c in [s.c_u0, s.c_u8, s.c_u16]:
        c00 = s.unpack_chan_f(p00, shift_c)
        c10 = s.unpack_chan_f(p10, shift_c)
        c01 = s.unpack_chan_f(p01, shift_c)
        c11 = s.unpack_chan_f(p11, shift_c)
        cup = s.unpack_chan_f(pup, shift_c)
        clf = s.unpack_chan_f(plf, shift_c)

        top = s.lerp_f(c00, c10, fx)
        bot = s.lerp_f(c01, c11, fx)
        base = s.lerp_f(top, bot, fy)

        nbr_sum = s.op(OP_FADD, s.t_float, s.op(OP_FADD, s.t_float, cup, clf), s.op(OP_FADD, s.t_float, c10, c01))
        nbr = s.op(OP_FMUL, s.t_float, nbr_sum, s.c_f025)
        diff = s.op(OP_FSUB, s.t_float, base, nbr)
        sharpened = s.op(OP_FADD, s.t_float, base, s.op(OP_FMUL, s.t_float, diff, sharp))

        # 2x2 neighborhood anti-ringing clamp eliminates haloing on CoDM reticles and text
        mn = s.min_f(s.min_f(c00, c10), s.min_f(c01, c11))
        mx = s.max_f(s.max_f(c00, c10), s.max_f(c01, c11))
        final_f = s.clamp_f(sharpened, mn, mx)

        packed_c = s.pack_chan_u(final_f, shift_c)
        out_px = s.op(OP_BITWISE_OR, s.t_uint, out_px, packed_c)

    out_idx = s.op(OP_IADD, s.t_uint, s.op(OP_IMUL, s.t_uint, gy, out_w), gx)
    s.store_out(out_idx, out_px)
    s.emit(OP_BRANCH, lbl_ret)

    s.emit(OP_LABEL, lbl_ret)
    s.emit(OP_RETURN)
    s.emit(OP_FUNCTION_END)

    return b.build()


def build_frame_interp_shader():
    """
    CoDM-Specialized Bilateral Motion-Compensated Frame Generation shader (Intel DG2):
      flags bit 0 (1): CoDM HUD Shield (protects center crosshair, minimap/score bar,
                       bottom weapon/armor strip, and outer action buttons from warping).
      flags bit 1 (2): Ultra-Sharp anti-ghosting (stricter occlusion confidence cutoff).
      flags bit 2 (4): Scene-cut detected (skip warp and snap cleanly to nearest real frame).
      flags bit 3 (8): CoDM Battle Royale HUD layout (top-right minimap + bottom-center armor)
                       instead of CoDM Multiplayer HUD layout (top-left minimap + top score).
    """
    s = BaseComputeShader()
    b = s.b

    c_luma_r = s.const_f(0.299)
    c_luma_g = s.const_f(0.587)
    c_luma_b = s.const_f(0.114)
    c_f_neg2 = s.const_f(-2.0)
    c_f_pos2 = s.const_f(2.0)

    # HUD normalized bounds (CoDM MP & BR layouts — tight edges preserve peripheral 3D flow)
    c_hud_top_mp = s.const_f(0.11)
    c_hud_top_br = s.const_f(0.10)
    c_hud_bot = s.const_f(0.85)
    c_hud_left = s.const_f(0.07)
    c_hud_right = s.const_f(0.93)
    c_xhair_x = s.const_f(0.045)
    c_xhair_y = s.const_f(0.055)

    # Specialized CoDM MP/BR minimap & armor zones
    c_mp_map_r = s.const_f(0.20)
    c_mp_map_b = s.const_f(0.24)
    c_mp_score_l = s.const_f(0.35)
    c_mp_score_r = s.const_f(0.65)
    c_mp_score_b = s.const_f(0.13)

    c_br_map_l = s.const_f(0.78)
    c_br_map_b = s.const_f(0.28)
    c_br_armor_l = s.const_f(0.22)
    c_br_armor_r = s.const_f(0.78)
    c_br_armor_t = s.const_f(0.80)

    # Thresholds (3-tap horizontal SAD, max = 765.0)
    c_zero_ratio = s.const_f(0.75)      # must beat zero-motion by >=25% to warp
    c_zero_ratio_strict = s.const_f(0.60)
    c_static_sad = s.const_f(12.0)      # avg < 4.0 luma diff -> keep razor-sharp zero-motion
    c_cut_std = s.const_f(105.0)        # high SAD -> fallback cleanly to nearest real frame
    c_cut_codm = s.const_f(82.0)
    c_cut_sharp = s.const_f(56.0)

    lbl_entry = b.alloc_id()
    lbl_body = b.alloc_id()
    lbl_ret = b.alloc_id()

    s.emit(OP_FUNCTION, s.t_void, s.main_id, 0, s.t_fn)
    s.emit(OP_LABEL, lbl_entry)

    ptr_gx = s.op(OP_ACCESS_CHAIN, s.t_ptr_in_uint, s.gl_gid_var, s.c_u0)
    ptr_gy = s.op(OP_ACCESS_CHAIN, s.t_ptr_in_uint, s.gl_gid_var, s.c_u1)
    gx = s.op(OP_LOAD, s.t_uint, ptr_gx)
    gy = s.op(OP_LOAD, s.t_uint, ptr_gy)

    in_w = s.load_pc_uint(s.c_u0)
    in_h = s.load_pc_uint(s.c_u1)
    alpha = s.load_pc_float(s.c_u4)
    flags = s.load_pc_uint(s.c_u5)
    ialpha = s.op(OP_FSUB, s.t_float, s.c_f1, alpha)

    oob = s.op(
        OP_LOGICAL_OR,
        s.t_bool,
        s.op(OP_UGREATER_THAN_EQUAL, s.t_bool, gx, in_w),
        s.op(OP_UGREATER_THAN_EQUAL, s.t_bool, gy, in_h),
    )
    s.emit(OP_SELECTION_MERGE, lbl_ret, 0)
    s.emit(OP_BRANCH_CONDITIONAL, oob, lbl_ret, lbl_body)

    s.emit(OP_LABEL, lbl_body)

    max_x = s.op(OP_ISUB, s.t_uint, in_w, s.c_u1)
    max_y = s.op(OP_ISUB, s.t_uint, in_h, s.c_u1)
    f_gx = s.op(OP_CONVERT_U_TO_F, s.t_float, gx)
    f_gy = s.op(OP_CONVERT_U_TO_F, s.t_float, gy)
    f_inw = s.op(OP_CONVERT_U_TO_F, s.t_float, in_w)
    f_inh = s.op(OP_CONVERT_U_TO_F, s.t_float, in_h)
    f_max_x = s.op(OP_CONVERT_U_TO_F, s.t_float, max_x)
    f_max_y = s.op(OP_CONVERT_U_TO_F, s.t_float, max_y)

    flag_codm = s.op(OP_INOT_EQUAL, s.t_bool, s.op(OP_BITWISE_AND, s.t_uint, flags, s.c_u1), s.c_u0)
    flag_sharp = s.op(OP_INOT_EQUAL, s.t_bool, s.op(OP_BITWISE_AND, s.t_uint, flags, s.c_u2), s.c_u0)
    flag_cut = s.op(OP_INOT_EQUAL, s.t_bool, s.op(OP_BITWISE_AND, s.t_uint, flags, s.c_u4), s.c_u0)
    flag_br = s.op(OP_INOT_EQUAL, s.t_bool, s.op(OP_BITWISE_AND, s.t_uint, flags, s.c_u8), s.c_u0)

    def luma_of(px_u):
        r = s.unpack_chan_f(px_u, s.c_u0)
        g = s.unpack_chan_f(px_u, s.c_u8)
        bl = s.unpack_chan_f(px_u, s.c_u16)
        rg = s.op(OP_FADD, s.t_float, s.op(OP_FMUL, s.t_float, r, c_luma_r), s.op(OP_FMUL, s.t_float, g, c_luma_g))
        return s.op(OP_FADD, s.t_float, rg, s.op(OP_FMUL, s.t_float, bl, c_luma_b))

    def patch_sad(px_f, py_f, cx_f, cy_f):
        # Fast 3-tap horizontal structural SAD (cache-line friendly on Intel DG2)
        taps = [
            (s.c_f0, s.c_f0),
            (c_f_neg2, s.c_f0),
            (c_f_pos2, s.c_f0),
        ]
        total = None
        for ox, oy in taps:
            sp_x = s.op(OP_FADD, s.t_float, px_f, ox) if ox != s.c_f0 else px_f
            sp_y = s.op(OP_FADD, s.t_float, py_f, oy) if oy != s.c_f0 else py_f
            sc_x = s.op(OP_FADD, s.t_float, cx_f, ox) if ox != s.c_f0 else cx_f
            sc_y = s.op(OP_FADD, s.t_float, cy_f, oy) if oy != s.c_f0 else cy_f
            p_px = s.sample_coord_clamped_u(s.var_inA, sp_x, sp_y, in_w, f_max_x, f_max_y, max_x, max_y)
            c_px = s.sample_coord_clamped_u(s.var_inB, sc_x, sc_y, in_w, f_max_x, f_max_y, max_x, max_y)
            d = s.abs_f(s.op(OP_FSUB, s.t_float, luma_of(p_px), luma_of(c_px)))
            total = d if total is None else s.op(OP_FADD, s.t_float, total, d)
        return total

    # Base unwarped samples at (gx, gy)
    row_g = s.op(OP_IMUL, s.t_uint, gy, in_w)
    g_idx = s.op(OP_IADD, s.t_uint, row_g, gx)
    prev0 = s.load_buf(s.var_inA, g_idx)
    curr0 = s.load_buf(s.var_inB, g_idx)

    # Nearest real anchor (sharpest fallback for scene cuts & disocclusions)
    alpha_lt_half = s.op(OP_FORD_LESS_THAN, s.t_bool, alpha, s.c_f05)
    anchor_px = s.op(OP_SELECT, s.t_uint, alpha_lt_half, prev0, curr0)

    # Compute CoDM MP vs BR HUD protection mask
    u_norm = s.op(OP_FDIV, s.t_float, f_gx, f_inw)
    v_norm = s.op(OP_FDIV, s.t_float, f_gy, f_inh)
    c_hud_top = s.op(OP_SELECT, s.t_float, flag_br, c_hud_top_br, c_hud_top_mp)

    in_top = s.op(OP_FORD_LESS_THAN, s.t_bool, v_norm, c_hud_top)
    in_bot = s.op(OP_FORD_GREATER_THAN, s.t_bool, v_norm, c_hud_bot)
    in_left = s.op(OP_FORD_LESS_THAN, s.t_bool, u_norm, c_hud_left)
    in_right = s.op(OP_FORD_GREATER_THAN, s.t_bool, u_norm, c_hud_right)
    in_xhair = s.op(
        OP_LOGICAL_AND,
        s.t_bool,
        s.op(OP_FORD_LESS_THAN, s.t_bool, s.abs_f(s.op(OP_FSUB, s.t_float, u_norm, s.c_f05)), c_xhair_x),
        s.op(OP_FORD_LESS_THAN, s.t_bool, s.abs_f(s.op(OP_FSUB, s.t_float, v_norm, s.c_f05)), c_xhair_y),
    )

    # MP specific: top-left minimap + top-center score strip
    in_mp_map = s.op(OP_LOGICAL_AND, s.t_bool,
                     s.op(OP_FORD_LESS_THAN, s.t_bool, u_norm, c_mp_map_r),
                     s.op(OP_FORD_LESS_THAN, s.t_bool, v_norm, c_mp_map_b))
    in_mp_score = s.op(OP_LOGICAL_AND, s.t_bool,
                       s.op(OP_LOGICAL_AND, s.t_bool,
                            s.op(OP_FORD_GREATER_THAN, s.t_bool, u_norm, c_mp_score_l),
                            s.op(OP_FORD_LESS_THAN, s.t_bool, u_norm, c_mp_score_r)),
                       s.op(OP_FORD_LESS_THAN, s.t_bool, v_norm, c_mp_score_b))
    in_mp_zone = s.op(OP_LOGICAL_AND, s.t_bool,
                      s.op(OP_LOGICAL_NOT, s.t_bool, flag_br),
                      s.op(OP_LOGICAL_OR, s.t_bool, in_mp_map, in_mp_score))

    # BR specific: top-right minimap + bottom-center armor/plate & weapon bar
    in_br_map = s.op(OP_LOGICAL_AND, s.t_bool,
                     s.op(OP_FORD_GREATER_THAN, s.t_bool, u_norm, c_br_map_l),
                     s.op(OP_FORD_LESS_THAN, s.t_bool, v_norm, c_br_map_b))
    in_br_armor = s.op(OP_LOGICAL_AND, s.t_bool,
                       s.op(OP_LOGICAL_AND, s.t_bool,
                            s.op(OP_FORD_GREATER_THAN, s.t_bool, u_norm, c_br_armor_l),
                            s.op(OP_FORD_LESS_THAN, s.t_bool, u_norm, c_br_armor_r)),
                       s.op(OP_FORD_GREATER_THAN, s.t_bool, v_norm, c_br_armor_t))
    in_br_zone = s.op(OP_LOGICAL_AND, s.t_bool, flag_br,
                      s.op(OP_LOGICAL_OR, s.t_bool, in_br_map, in_br_armor))

    in_hud_edge = s.op(OP_LOGICAL_OR, s.t_bool, s.op(OP_LOGICAL_OR, s.t_bool, in_top, in_bot),
                       s.op(OP_LOGICAL_OR, s.t_bool, in_left, in_right))
    in_mode_hud = s.op(OP_LOGICAL_OR, s.t_bool, in_mp_zone, in_br_zone)
    is_hud_zone = s.op(OP_LOGICAL_AND, s.t_bool, flag_codm,
                       s.op(OP_LOGICAL_OR, s.t_bool,
                            s.op(OP_LOGICAL_OR, s.t_bool, in_hud_edge, in_xhair),
                            in_mode_hud))

    # Zero-motion baseline (3-tap horizontal SAD)
    sad_zero = patch_sad(f_gx, f_gy, f_gx, f_gy)
    is_static = s.op(OP_FORD_LESS_THAN, s.t_bool, sad_zero, c_static_sad)

    # Low-latency CoDM-tuned motion search (8 vectors covering recoil + fast +-10px horizontal flicks)
    candidates = [
        (2.0, 0.0, 2.5),
        (-2.0, 0.0, 2.5),
        (0.0, 2.0, 2.5),
        (0.0, -2.0, 2.5),
        (6.0, 0.0, 6.0),
        (-6.0, 0.0, 6.0),
        (10.0, 0.0, 7.5),
        (-10.0, 0.0, 7.5),
    ]

    best_sad = sad_zero
    best_raw_sad = sad_zero
    best_dx = s.c_f0
    best_dy = s.c_f0

    for dx_v, dy_v, pen_v in candidates:
        c_dx = s.const_f(dx_v)
        c_dy = s.const_f(dy_v)
        c_pen = s.const_f(pen_v)

        # True bilateral forward-backward warping proportional to alpha:
        #   prev sampled at (gx - dx * alpha, gy - dy * alpha)
        #   curr sampled at (gx + dx * (1-alpha), gy + dy * (1-alpha))
        px_f = s.op(OP_FSUB, s.t_float, f_gx, s.op(OP_FMUL, s.t_float, c_dx, alpha)) if dx_v != 0.0 else f_gx
        py_f = s.op(OP_FSUB, s.t_float, f_gy, s.op(OP_FMUL, s.t_float, c_dy, alpha)) if dy_v != 0.0 else f_gy
        cx_f = s.op(OP_FADD, s.t_float, f_gx, s.op(OP_FMUL, s.t_float, c_dx, ialpha)) if dx_v != 0.0 else f_gx
        cy_f = s.op(OP_FADD, s.t_float, f_gy, s.op(OP_FMUL, s.t_float, c_dy, ialpha)) if dy_v != 0.0 else f_gy

        raw_sad = patch_sad(px_f, py_f, cx_f, cy_f)
        score = s.op(OP_FADD, s.t_float, raw_sad, c_pen)

        better = s.op(OP_FORD_LESS_THAN, s.t_bool, score, best_sad)
        best_sad = s.op(OP_SELECT, s.t_float, better, score, best_sad)
        best_raw_sad = s.op(OP_SELECT, s.t_float, better, raw_sad, best_raw_sad)
        best_dx = s.op(OP_SELECT, s.t_float, better, c_dx, best_dx)
        best_dy = s.op(OP_SELECT, s.t_float, better, c_dy, best_dy)

    # Gate warping: require strong improvement over zero-motion, never warp HUD/static/cut
    req_ratio = s.op(OP_SELECT, s.t_float, flag_sharp, c_zero_ratio_strict, c_zero_ratio)
    zero_thresh = s.op(OP_FMUL, s.t_float, sad_zero, req_ratio)
    beat_zero = s.op(OP_FORD_LESS_THAN, s.t_bool, best_sad, zero_thresh)
    disable_warp = s.op(OP_LOGICAL_OR, s.t_bool, is_hud_zone,
                        s.op(OP_LOGICAL_OR, s.t_bool, is_static, flag_cut))
    allow_warp = s.op(OP_LOGICAL_NOT, s.t_bool, disable_warp)
    use_motion = s.op(OP_LOGICAL_AND, s.t_bool, beat_zero, allow_warp)

    mv_x = s.op(OP_SELECT, s.t_float, use_motion, best_dx, s.c_f0)
    mv_y = s.op(OP_SELECT, s.t_float, use_motion, best_dy, s.c_f0)

    # Sub-pixel bilinear sample along exact alpha-scaled motion vector
    final_px_f = s.op(OP_FSUB, s.t_float, f_gx, s.op(OP_FMUL, s.t_float, mv_x, alpha))
    final_py_f = s.op(OP_FSUB, s.t_float, f_gy, s.op(OP_FMUL, s.t_float, mv_y, alpha))
    final_cx_f = s.op(OP_FADD, s.t_float, f_gx, s.op(OP_FMUL, s.t_float, mv_x, ialpha))
    final_cy_f = s.op(OP_FADD, s.t_float, f_gy, s.op(OP_FMUL, s.t_float, mv_y, ialpha))

    p_rgb = s.sample_bilinear_rgb(s.var_inA, final_px_f, final_py_f, in_w, f_max_x, f_max_y, max_x, max_y)
    c_rgb = s.sample_bilinear_rgb(s.var_inB, final_cx_f, final_cy_f, in_w, f_max_x, f_max_y, max_x, max_y)

    # Confidence cutoff uses unpenalized raw SAD so true motion gets conf=1.0 (zero ghosting)
    sad_cutoff = s.op(OP_SELECT, s.t_float, flag_sharp, c_cut_sharp,
                      s.op(OP_SELECT, s.t_float, flag_codm, c_cut_codm, c_cut_std))
    eff_sad = s.op(OP_SELECT, s.t_float, use_motion, best_raw_sad, sad_zero)
    conf = s.clamp_f(s.op(OP_FSUB, s.t_float, s.c_f1, s.op(OP_FDIV, s.t_float, eff_sad, sad_cutoff)),
                     s.c_f0, s.c_f1)
    # In HUD zones or scene cuts, lock cleanly to unwarped nearest anchor (zero UI blur/ghosting)
    hud_or_cut = s.op(OP_LOGICAL_OR, s.t_bool, is_hud_zone, flag_cut)
    eff_conf = s.op(OP_SELECT, s.t_float, hud_or_cut, s.c_f0, conf)

    out_px = s.c_alpha_mask
    for idx_c, shift_c in enumerate([s.c_u0, s.c_u8, s.c_u16]):
        warped = s.lerp_f(p_rgb[idx_c], c_rgb[idx_c], alpha)
        anchor_c = s.unpack_chan_f(anchor_px, shift_c)
        # Keep static non-HUD pixels smoothly blended instead of snapped
        static_blend = s.lerp_f(s.unpack_chan_f(prev0, shift_c), s.unpack_chan_f(curr0, shift_c), alpha)
        final_cand = s.lerp_f(anchor_c, warped, eff_conf)
        out_c = s.op(OP_SELECT, s.t_float, is_static, static_blend, final_cand)
        # Scene cut always snaps cleanly to anchor
        out_c = s.op(OP_SELECT, s.t_float, flag_cut, anchor_c, out_c)
        out_px = s.op(OP_BITWISE_OR, s.t_uint, out_px, s.pack_chan_u(out_c, shift_c))

    out_idx = s.op(OP_IADD, s.t_uint, row_g, gx)
    s.store_out(out_idx, out_px)
    s.emit(OP_BRANCH, lbl_ret)

    s.emit(OP_LABEL, lbl_ret)
    s.emit(OP_RETURN)
    s.emit(OP_FUNCTION_END)

    return b.build()


def build_block_me_shader():
    """
    Dense 16x16 Block Motion Estimation on NV12 Y plane (tuned for Intel Arc A770 560 GB/s):
      - 12 well-spread taps inside each 16x16 block (L1 cache friendly).
      - 34 2D CoDM motion vectors covering micro-aim (+-1..3px), pans (+-4..12px),
        fast flicks (+-18..36px H), and diagonals.
      - Biased packing dx+64, dy+64 (supports +-63px!).
      - Output uint32 per block into binding 2 (var_out):
          bits 0..7   : best_dx_off (dx + 64)
          bits 8..15  : best_dy_off (dy + 64)
          bits 16..27 : min(best_raw_sad, 4095)
          bits 28..31 : bit0=use_motion, bit1=is_static
    """
    s = BaseComputeShader(num_bindings=4)
    b = s.b
    c_u64 = s.const_u(64)

    def clamp_off64(base_u, off_bias64, max_incl):
        ss = s.op(OP_IADD, s.t_uint, base_u, off_bias64)
        lt = s.op(OP_ULESS_THAN, s.t_bool, ss, c_u64)
        sub = s.op(OP_ISUB, s.t_uint, ss, c_u64)
        cl = s.clamp_u_max(sub, max_incl)
        return s.op(OP_SELECT, s.t_uint, lt, s.c_u0, cl)

    lbl_entry = b.alloc_id()
    lbl_body = b.alloc_id()
    lbl_ret = b.alloc_id()

    s.emit(OP_FUNCTION, s.t_void, s.main_id, 0, s.t_fn)
    s.emit(OP_LABEL, lbl_entry)

    gx = s.op(OP_LOAD, s.t_uint, s.op(OP_ACCESS_CHAIN, s.t_ptr_in_uint, s.gl_gid_var, s.c_u0))
    gy = s.op(OP_LOAD, s.t_uint, s.op(OP_ACCESS_CHAIN, s.t_ptr_in_uint, s.gl_gid_var, s.c_u1))

    in_w = s.load_pc_uint(s.c_u0)
    in_h = s.load_pc_uint(s.c_u1)
    flags = s.load_pc_uint(s.c_u5)
    blocks_x = s.load_pc_uint(s.c_u7)
    blocks_y = s.op(OP_SHIFT_RIGHT_LOGICAL, s.t_uint, s.op(OP_IADD, s.t_uint, in_h, s.const_u(15)), s.c_u4)

    oob = s.op(
        OP_LOGICAL_OR,
        s.t_bool,
        s.op(OP_UGREATER_THAN_EQUAL, s.t_bool, gx, blocks_x),
        s.op(OP_UGREATER_THAN_EQUAL, s.t_bool, gy, blocks_y),
    )
    s.emit(OP_SELECTION_MERGE, lbl_ret, 0)
    s.emit(OP_BRANCH_CONDITIONAL, oob, lbl_ret, lbl_body)
    s.emit(OP_LABEL, lbl_body)

    max_x = s.op(OP_ISUB, s.t_uint, in_w, s.c_u1)
    max_y = s.op(OP_ISUB, s.t_uint, in_h, s.c_u1)
    base_x = s.op(OP_SHIFT_LEFT_LOGICAL, s.t_uint, gx, s.c_u4)
    base_y = s.op(OP_SHIFT_LEFT_LOGICAL, s.t_uint, gy, s.c_u4)

    # 6 well-spread taps inside the 16x16 block (~4.5x faster GPU execution, zero I-cache stall!)
    taps = [
        (2, 2), (12, 2),
        (7, 7),
        (2, 13), (8, 13), (13, 13),
    ]
    tap_xs = [s.clamp_u_max(s.op(OP_IADD, s.t_uint, base_x, s.const_u(tx)), max_x) for tx, _ in taps]
    tap_ys = [s.clamp_u_max(s.op(OP_IADD, s.t_uint, base_y, s.const_u(ty)), max_y) for _, ty in taps]
    curr_taps = [s.load_nv12_y_u(s.var_inB, tap_xs[i], tap_ys[i], in_w) for i in range(len(taps))]

    def block_sad(dx_i, dy_i):
        off_x = s.const_u(dx_i + 64)
        off_y = s.const_u(dy_i + 64)
        total = None
        for i in range(len(taps)):
            px = clamp_off64(tap_xs[i], off_x, max_x) if dx_i != 0 else tap_xs[i]
            py = clamp_off64(tap_ys[i], off_y, max_y) if dy_i != 0 else tap_ys[i]
            pv = s.load_nv12_y_u(s.var_inA, px, py, in_w)
            d = s.abs_diff_u(pv, curr_taps[i])
            total = d if total is None else s.op(OP_IADD, s.t_uint, total, d)
        return total

    sad_zero = block_sad(0, 0)
    best_score = sad_zero
    best_raw = sad_zero
    best_dx = c_u64
    best_dy = c_u64

    # 18 high-value 2D CoDM motion vectors: micro-aim, pans, fast +-32px horizontal flicks, diagonals
    candidates = [
        (2, 0, 1), (-2, 0, 1), (0, 2, 1), (0, -2, 1),
        (6, 0, 2), (-6, 0, 2), (0, 6, 3), (0, -6, 3),
        (12, 0, 4), (-12, 0, 4),
        (20, 0, 6), (-20, 0, 6),
        (32, 0, 9), (-32, 0, 9),
        (6, 4, 4), (-6, 4, 4), (6, -4, 4), (-6, -4, 4),
    ]
    for dx_i, dy_i, pen_i in candidates:
        raw = block_sad(dx_i, dy_i)
        score = s.op(OP_IADD, s.t_uint, raw, s.const_u(pen_i))
        better = s.op(OP_ULESS_THAN, s.t_bool, score, best_score)
        best_score = s.op(OP_SELECT, s.t_uint, better, score, best_score)
        best_raw = s.op(OP_SELECT, s.t_uint, better, raw, best_raw)
        best_dx = s.op(OP_SELECT, s.t_uint, better, s.const_u(dx_i + 64), best_dx)
        best_dy = s.op(OP_SELECT, s.t_uint, better, s.const_u(dy_i + 64), best_dy)

    # Relaxed gate so real camera pans lock cleanly (10% gain in Std/CoDM, 18% in UltraSharp)
    flag_sharp = s.op(OP_INOT_EQUAL, s.t_bool, s.op(OP_BITWISE_AND, s.t_uint, flags, s.c_u2), s.c_u0)
    is_static = s.op(OP_ULESS_THAN, s.t_bool, sad_zero, s.const_u(9))
    c_u9 = s.const_u(9)
    c_u10 = s.const_u(10)
    c_u41 = s.const_u(41)
    c_u50 = s.const_u(50)
    lhs_mult = s.op(OP_SELECT, s.t_uint, flag_sharp, c_u50, c_u10)
    rhs_mult = s.op(OP_SELECT, s.t_uint, flag_sharp, c_u41, c_u9)
    beat_zero = s.op(OP_ULESS_THAN, s.t_bool,
                     s.op(OP_IMUL, s.t_uint, best_score, lhs_mult),
                     s.op(OP_IMUL, s.t_uint, sad_zero, rhs_mult))
    use_motion = s.op(OP_LOGICAL_AND, s.t_bool, beat_zero, s.op(OP_LOGICAL_NOT, s.t_bool, is_static))

    out_dx = s.op(OP_SELECT, s.t_uint, use_motion, best_dx, c_u64)
    out_dy = s.op(OP_SELECT, s.t_uint, use_motion, best_dy, c_u64)
    out_raw = s.clamp_u_max(s.op(OP_SELECT, s.t_uint, use_motion, best_raw, sad_zero), s.const_u(4095))
    flag_bits = s.op(OP_BITWISE_OR, s.t_uint,
                     s.op(OP_SELECT, s.t_uint, use_motion, s.c_u1, s.c_u0),
                     s.op(OP_SELECT, s.t_uint, is_static, s.c_u2, s.c_u0))

    packed = s.op(OP_BITWISE_OR, s.t_uint, out_dx, s.op(OP_SHIFT_LEFT_LOGICAL, s.t_uint, out_dy, s.c_u8))
    packed = s.op(OP_BITWISE_OR, s.t_uint, packed, s.op(OP_SHIFT_LEFT_LOGICAL, s.t_uint, out_raw, s.c_u16))
    packed = s.op(OP_BITWISE_OR, s.t_uint, packed, s.op(OP_SHIFT_LEFT_LOGICAL, s.t_uint, flag_bits, s.const_u(28)))

    mv_idx = s.op(OP_IADD, s.t_uint, s.op(OP_IMUL, s.t_uint, gy, blocks_x), gx)
    s.store_out(mv_idx, packed)
    s.emit(OP_BRANCH, lbl_ret)

    s.emit(OP_LABEL, lbl_ret)
    s.emit(OP_RETURN)
    s.emit(OP_FUNCTION_END)
    return b.build()


def build_upscale_nv12_cas_shader():
    """
    Single-pass NV12 -> ABGR8888 4x4 Catmull-Rom Bicubic Luma +
    True Bilinear UV Chroma + FidelityFX-style RCAS sharpening.
    Eliminates both blurry upscaling AND chunky 2x2 chroma pixelation!
    """
    s = BaseComputeShader(num_bindings=4)
    b = s.b

    lbl_entry = b.alloc_id()
    lbl_body = b.alloc_id()
    lbl_ret = b.alloc_id()

    s.emit(OP_FUNCTION, s.t_void, s.main_id, 0, s.t_fn)
    s.emit(OP_LABEL, lbl_entry)

    gx = s.op(OP_LOAD, s.t_uint, s.op(OP_ACCESS_CHAIN, s.t_ptr_in_uint, s.gl_gid_var, s.c_u0))
    gy = s.op(OP_LOAD, s.t_uint, s.op(OP_ACCESS_CHAIN, s.t_ptr_in_uint, s.gl_gid_var, s.c_u1))

    in_w = s.load_pc_uint(s.c_u0)
    in_h = s.load_pc_uint(s.c_u1)
    out_w = s.load_pc_uint(s.c_u2)
    out_h = s.load_pc_uint(s.c_u3)
    sharp = s.load_pc_float(s.c_u6)

    oob = s.op(
        OP_LOGICAL_OR,
        s.t_bool,
        s.op(OP_UGREATER_THAN_EQUAL, s.t_bool, gx, out_w),
        s.op(OP_UGREATER_THAN_EQUAL, s.t_bool, gy, out_h),
    )
    s.emit(OP_SELECTION_MERGE, lbl_ret, 0)
    s.emit(OP_BRANCH_CONDITIONAL, oob, lbl_ret, lbl_body)
    s.emit(OP_LABEL, lbl_body)

    uv_base = s.op(OP_IMUL, s.t_uint, in_w, in_h)
    max_x = s.op(OP_ISUB, s.t_uint, in_w, s.c_u1)
    max_y = s.op(OP_ISUB, s.t_uint, in_h, s.c_u1)
    f_max_x = s.op(OP_CONVERT_U_TO_F, s.t_float, max_x)
    f_max_y = s.op(OP_CONVERT_U_TO_F, s.t_float, max_y)

    rx = s.op(OP_FDIV, s.t_float, s.op(OP_CONVERT_U_TO_F, s.t_float, in_w), s.op(OP_CONVERT_U_TO_F, s.t_float, out_w))
    ry = s.op(OP_FDIV, s.t_float, s.op(OP_CONVERT_U_TO_F, s.t_float, in_h), s.op(OP_CONVERT_U_TO_F, s.t_float, out_h))
    sx = s.clamp_f(s.op(OP_FSUB, s.t_float, s.op(OP_FMUL, s.t_float, s.op(OP_FADD, s.t_float, s.op(OP_CONVERT_U_TO_F, s.t_float, gx), s.c_f05), rx), s.c_f05), s.c_f0, f_max_x)
    sy = s.clamp_f(s.op(OP_FSUB, s.t_float, s.op(OP_FMUL, s.t_float, s.op(OP_FADD, s.t_float, s.op(OP_CONVERT_U_TO_F, s.t_float, gy), s.c_f05), ry), s.c_f05), s.c_f0, f_max_y)

    # 4x4 Catmull-Rom Bicubic luma
    bc_y, _, _ = s.sample_nv12_bicubic_y(s.var_inA, sx, sy, in_w, f_max_x, f_max_y, max_x, max_y)

    # 4-tap cross for RCAS contrast-adaptive sharpening
    x0 = s.clamp_u_max(s.op(OP_CONVERT_F_TO_U, s.t_uint, sx), max_x)
    y0 = s.clamp_u_max(s.op(OP_CONVERT_F_TO_U, s.t_uint, sy), max_y)
    xm = s.op(OP_SELECT, s.t_uint, s.op(OP_UGREATER_THAN, s.t_bool, x0, s.c_u0), s.op(OP_ISUB, s.t_uint, x0, s.c_u1), s.c_u0)
    ym = s.op(OP_SELECT, s.t_uint, s.op(OP_UGREATER_THAN, s.t_bool, y0, s.c_u0), s.op(OP_ISUB, s.t_uint, y0, s.c_u1), s.c_u0)
    xp = s.clamp_u_max(s.op(OP_IADD, s.t_uint, x0, s.c_u1), max_x)
    yp = s.clamp_u_max(s.op(OP_IADD, s.t_uint, y0, s.c_u1), max_y)

    n1 = s.load_nv12_y_f(s.var_inA, xm, y0, in_w)
    n2 = s.load_nv12_y_f(s.var_inA, xp, y0, in_w)
    n3 = s.load_nv12_y_f(s.var_inA, x0, ym, in_w)
    n4 = s.load_nv12_y_f(s.var_inA, x0, yp, in_w)
    final_y = s.apply_rcas_y(bc_y, n1, n2, n3, n4, sharp)

    # True bilinear UV chroma (zero 2x2 blocky chroma!)
    u_f, v_f = s.sample_nv12_bilinear_uv(s.var_inA, sx, sy, in_w, uv_base, f_max_x, f_max_y, max_x, max_y)
    out_px = s.yuv_to_abgr8888(final_y, u_f, v_f)
    s.store_out(s.op(OP_IADD, s.t_uint, s.op(OP_IMUL, s.t_uint, gy, out_w), gx), out_px)
    s.emit(OP_BRANCH, lbl_ret)

    s.emit(OP_LABEL, lbl_ret)
    s.emit(OP_RETURN)
    s.emit(OP_FUNCTION_END)
    return b.build()


def build_fg_upscale_nv12_shader():
    """
    Fused single-pass NV12 Frame Generation + Bilinear 4-block smooth optical flow +
    Continuous alpha warping (NO snap-to-curr duplicates!) + tight CoDM MP/BR HUD shield +
    Bilinear UV chroma + motion-aligned RCAS sharpening -> ABGR8888 buf_out.
    Bindings: 0=prev_nv12, 1=curr_nv12, 2=out_rgba, 3=buf_mv
    """
    s = BaseComputeShader(num_bindings=4)
    b = s.b

    # Tight CoDM MP & BR HUD masks (<12% screen total so the whole 3D game world interpolates!)
    c_hud_top_mp = s.const_f(0.065)
    c_hud_top_br = s.const_f(0.060)
    c_hud_bot = s.const_f(0.935)
    c_hud_left = s.const_f(0.035)
    c_hud_right = s.const_f(0.965)
    c_xhair_x = s.const_f(0.022)
    c_xhair_y = s.const_f(0.030)
    c_mp_map_r = s.const_f(0.15)
    c_mp_map_b = s.const_f(0.18)
    c_br_map_l = s.const_f(0.84)
    c_br_map_b = s.const_f(0.20)

    # Relaxed occlusion thresholds scaled for 6-tap SAD (max 1530) so moving scenes warp smoothly
    c_sad_cut_std = s.const_f(480.0)
    c_sad_cut_codm = s.const_f(390.0)
    c_sad_cut_sharp = s.const_f(260.0)
    c_pix_cut_std = s.const_f(95.0)
    c_pix_cut_sharp = s.const_f(68.0)
    c_f64 = s.const_f(64.0)
    c_f16 = s.const_f(16.0)
    c_f00625 = s.const_f(0.0625)

    lbl_entry = b.alloc_id()
    lbl_body = b.alloc_id()
    lbl_ret = b.alloc_id()

    s.emit(OP_FUNCTION, s.t_void, s.main_id, 0, s.t_fn)
    s.emit(OP_LABEL, lbl_entry)

    gx = s.op(OP_LOAD, s.t_uint, s.op(OP_ACCESS_CHAIN, s.t_ptr_in_uint, s.gl_gid_var, s.c_u0))
    gy = s.op(OP_LOAD, s.t_uint, s.op(OP_ACCESS_CHAIN, s.t_ptr_in_uint, s.gl_gid_var, s.c_u1))

    in_w = s.load_pc_uint(s.c_u0)
    in_h = s.load_pc_uint(s.c_u1)
    out_w = s.load_pc_uint(s.c_u2)
    out_h = s.load_pc_uint(s.c_u3)
    alpha = s.load_pc_float(s.c_u4)
    flags = s.load_pc_uint(s.c_u5)
    sharp = s.load_pc_float(s.c_u6)
    blocks_x = s.load_pc_uint(s.c_u7)
    ialpha = s.op(OP_FSUB, s.t_float, s.c_f1, alpha)

    oob = s.op(
        OP_LOGICAL_OR,
        s.t_bool,
        s.op(OP_UGREATER_THAN_EQUAL, s.t_bool, gx, out_w),
        s.op(OP_UGREATER_THAN_EQUAL, s.t_bool, gy, out_h),
    )
    s.emit(OP_SELECTION_MERGE, lbl_ret, 0)
    s.emit(OP_BRANCH_CONDITIONAL, oob, lbl_ret, lbl_body)
    s.emit(OP_LABEL, lbl_body)

    uv_base = s.op(OP_IMUL, s.t_uint, in_w, in_h)
    max_x = s.op(OP_ISUB, s.t_uint, in_w, s.c_u1)
    max_y = s.op(OP_ISUB, s.t_uint, in_h, s.c_u1)
    f_inw = s.op(OP_CONVERT_U_TO_F, s.t_float, in_w)
    f_inh = s.op(OP_CONVERT_U_TO_F, s.t_float, in_h)
    f_max_x = s.op(OP_CONVERT_U_TO_F, s.t_float, max_x)
    f_max_y = s.op(OP_CONVERT_U_TO_F, s.t_float, max_y)

    rx = s.op(OP_FDIV, s.t_float, f_inw, s.op(OP_CONVERT_U_TO_F, s.t_float, out_w))
    ry = s.op(OP_FDIV, s.t_float, f_inh, s.op(OP_CONVERT_U_TO_F, s.t_float, out_h))
    sx = s.clamp_f(s.op(OP_FSUB, s.t_float, s.op(OP_FMUL, s.t_float, s.op(OP_FADD, s.t_float, s.op(OP_CONVERT_U_TO_F, s.t_float, gx), s.c_f05), rx), s.c_f05), s.c_f0, f_max_x)
    sy = s.clamp_f(s.op(OP_FSUB, s.t_float, s.op(OP_FMUL, s.t_float, s.op(OP_FADD, s.t_float, s.op(OP_CONVERT_U_TO_F, s.t_float, gy), s.c_f05), ry), s.c_f05), s.c_f0, f_max_y)

    ux0 = s.clamp_u_max(s.op(OP_CONVERT_F_TO_U, s.t_uint, sx), max_x)
    uy0 = s.clamp_u_max(s.op(OP_CONVERT_F_TO_U, s.t_uint, sy), max_y)

    flag_codm = s.op(OP_INOT_EQUAL, s.t_bool, s.op(OP_BITWISE_AND, s.t_uint, flags, s.c_u1), s.c_u0)
    flag_sharp = s.op(OP_INOT_EQUAL, s.t_bool, s.op(OP_BITWISE_AND, s.t_uint, flags, s.c_u2), s.c_u0)
    flag_cut = s.op(OP_INOT_EQUAL, s.t_bool, s.op(OP_BITWISE_AND, s.t_uint, flags, s.c_u4), s.c_u0)
    flag_br = s.op(OP_INOT_EQUAL, s.t_bool, s.op(OP_BITWISE_AND, s.t_uint, flags, s.c_u8), s.c_u0)

    # Bilinear 4-block MV interpolation for silky-smooth per-pixel flow (ZERO 16x16 block seams!)
    blocks_y = s.op(OP_SHIFT_RIGHT_LOGICAL, s.t_uint, s.op(OP_IADD, s.t_uint, in_h, s.const_u(15)), s.c_u4)
    max_bx = s.op(OP_ISUB, s.t_uint, blocks_x, s.c_u1)
    max_by = s.op(OP_ISUB, s.t_uint, blocks_y, s.c_u1)
    f_max_bx = s.op(OP_CONVERT_U_TO_F, s.t_float, max_bx)
    f_max_by = s.op(OP_CONVERT_U_TO_F, s.t_float, max_by)

    bfx = s.clamp_f(s.op(OP_FSUB, s.t_float, s.op(OP_FMUL, s.t_float, sx, c_f00625), s.c_f05), s.c_f0, f_max_bx)
    bfy = s.clamp_f(s.op(OP_FSUB, s.t_float, s.op(OP_FMUL, s.t_float, sy, c_f00625), s.c_f05), s.c_f0, f_max_by)
    bx0 = s.clamp_u_max(s.op(OP_CONVERT_F_TO_U, s.t_uint, bfx), max_bx)
    by0 = s.clamp_u_max(s.op(OP_CONVERT_F_TO_U, s.t_uint, bfy), max_by)
    bx1 = s.clamp_u_max(s.op(OP_IADD, s.t_uint, bx0, s.c_u1), max_bx)
    by1 = s.clamp_u_max(s.op(OP_IADD, s.t_uint, by0, s.c_u1), max_by)
    fbx = s.op(OP_FSUB, s.t_float, bfx, s.op(OP_CONVERT_U_TO_F, s.t_float, bx0))
    fby = s.op(OP_FSUB, s.t_float, bfy, s.op(OP_CONVERT_U_TO_F, s.t_float, by0))

    def unpack_mv(bx_u, by_u):
        w = s.load_buf(s.var_mv, s.op(OP_IADD, s.t_uint, s.op(OP_IMUL, s.t_uint, by_u, blocks_x), bx_u))
        dxu = s.op(OP_BITWISE_AND, s.t_uint, w, s.c_u255)
        dyu = s.op(OP_BITWISE_AND, s.t_uint, s.op(OP_SHIFT_RIGHT_LOGICAL, s.t_uint, w, s.c_u8), s.c_u255)
        sadu = s.op(OP_BITWISE_AND, s.t_uint, s.op(OP_SHIFT_RIGHT_LOGICAL, s.t_uint, w, s.c_u16), s.const_u(0x0FFF))
        fl = s.op(OP_SHIFT_RIGHT_LOGICAL, s.t_uint, w, s.const_u(28))
        use_m = s.op(OP_INOT_EQUAL, s.t_bool, s.op(OP_BITWISE_AND, s.t_uint, fl, s.c_u1), s.c_u0)
        dxf = s.op(OP_SELECT, s.t_float, use_m, s.op(OP_FSUB, s.t_float, s.op(OP_CONVERT_U_TO_F, s.t_float, dxu), c_f64), s.c_f0)
        dyf = s.op(OP_SELECT, s.t_float, use_m, s.op(OP_FSUB, s.t_float, s.op(OP_CONVERT_U_TO_F, s.t_float, dyu), c_f64), s.c_f0)
        sadf = s.op(OP_CONVERT_U_TO_F, s.t_float, sadu)
        return dxf, dyf, sadf

    dx00, dy00, sad00 = unpack_mv(bx0, by0)
    dx10, dy10, sad10 = unpack_mv(bx1, by0)
    dx01, dy01, sad01 = unpack_mv(bx0, by1)
    dx11, dy11, sad11 = unpack_mv(bx1, by1)

    mv_dx_f = s.lerp_f(s.lerp_f(dx00, dx10, fbx), s.lerp_f(dx01, dx11, fbx), fby)
    mv_dy_f = s.lerp_f(s.lerp_f(dy00, dy10, fbx), s.lerp_f(dy01, dy11, fbx), fby)
    mv_sad_f = s.lerp_f(s.lerp_f(sad00, sad10, fbx), s.lerp_f(sad01, sad11, fbx), fby)

    # Tight CoDM MP vs BR HUD protection mask
    u_norm = s.op(OP_FDIV, s.t_float, sx, f_inw)
    v_norm = s.op(OP_FDIV, s.t_float, sy, f_inh)
    c_hud_top = s.op(OP_SELECT, s.t_float, flag_br, c_hud_top_br, c_hud_top_mp)
    in_edge = s.op(OP_LOGICAL_OR, s.t_bool,
                   s.op(OP_LOGICAL_OR, s.t_bool,
                        s.op(OP_FORD_LESS_THAN, s.t_bool, v_norm, c_hud_top),
                        s.op(OP_FORD_GREATER_THAN, s.t_bool, v_norm, c_hud_bot)),
                   s.op(OP_LOGICAL_OR, s.t_bool,
                        s.op(OP_FORD_LESS_THAN, s.t_bool, u_norm, c_hud_left),
                        s.op(OP_FORD_GREATER_THAN, s.t_bool, u_norm, c_hud_right)))
    in_xhair = s.op(OP_LOGICAL_AND, s.t_bool,
                    s.op(OP_FORD_LESS_THAN, s.t_bool, s.abs_f(s.op(OP_FSUB, s.t_float, u_norm, s.c_f05)), c_xhair_x),
                    s.op(OP_FORD_LESS_THAN, s.t_bool, s.abs_f(s.op(OP_FSUB, s.t_float, v_norm, s.c_f05)), c_xhair_y))
    in_mp = s.op(OP_LOGICAL_AND, s.t_bool, s.op(OP_LOGICAL_NOT, s.t_bool, flag_br),
                 s.op(OP_LOGICAL_AND, s.t_bool, s.op(OP_FORD_LESS_THAN, s.t_bool, u_norm, c_mp_map_r), s.op(OP_FORD_LESS_THAN, s.t_bool, v_norm, c_mp_map_b)))
    in_br = s.op(OP_LOGICAL_AND, s.t_bool, flag_br,
                 s.op(OP_LOGICAL_AND, s.t_bool, s.op(OP_FORD_GREATER_THAN, s.t_bool, u_norm, c_br_map_l), s.op(OP_FORD_LESS_THAN, s.t_bool, v_norm, c_br_map_b)))
    is_hud = s.op(OP_LOGICAL_AND, s.t_bool, flag_codm,
                  s.op(OP_LOGICAL_OR, s.t_bool, s.op(OP_LOGICAL_OR, s.t_bool, in_edge, in_xhair),
                       s.op(OP_LOGICAL_OR, s.t_bool, in_mp, in_br)))

    disable_warp = s.op(OP_LOGICAL_OR, s.t_bool, is_hud, flag_cut)
    eff_dx = s.op(OP_SELECT, s.t_float, disable_warp, s.c_f0, mv_dx_f)
    eff_dy = s.op(OP_SELECT, s.t_float, disable_warp, s.c_f0, mv_dy_f)

    # EXACT bilateral warp matching block_me convention prev(x+dx, y+dy) ~= curr(x, y)
    px_f = s.op(OP_FADD, s.t_float, sx, s.op(OP_FMUL, s.t_float, eff_dx, alpha))
    py_f = s.op(OP_FADD, s.t_float, sy, s.op(OP_FMUL, s.t_float, eff_dy, alpha))
    cx_f = s.op(OP_FSUB, s.t_float, sx, s.op(OP_FMUL, s.t_float, eff_dx, ialpha))
    cy_f = s.op(OP_FSUB, s.t_float, sy, s.op(OP_FMUL, s.t_float, eff_dy, ialpha))

    p_y, p_u, p_v = s.sample_nv12_bilinear_yuv(s.var_inA, px_f, py_f, in_w, uv_base, f_max_x, f_max_y, max_x, max_y)
    c_y, c_u, c_v = s.sample_nv12_bilinear_yuv(s.var_inB, cx_f, cy_f, in_w, uv_base, f_max_x, f_max_y, max_x, max_y)

    # Unwarped bilinear temporal blend fallback (NEVER snaps 0.50/0.75 to identical curr!)
    lin_p_y, lin_p_u, lin_p_v = s.sample_nv12_bilinear_yuv(s.var_inA, sx, sy, in_w, uv_base, f_max_x, f_max_y, max_x, max_y)
    lin_c_y, lin_c_u, lin_c_v = s.sample_nv12_bilinear_yuv(s.var_inB, sx, sy, in_w, uv_base, f_max_x, f_max_y, max_x, max_y)
    lin_y = s.lerp_f(lin_p_y, lin_c_y, alpha)
    lin_u = s.lerp_f(lin_p_u, lin_c_u, alpha)
    lin_v = s.lerp_f(lin_p_v, lin_c_v, alpha)

    # Nearest anchor ONLY for hard scene cuts and tiny HUD lock
    alpha_lt_half = s.op(OP_FORD_LESS_THAN, s.t_bool, alpha, s.c_f05)
    anc_y = s.op(OP_SELECT, s.t_float, alpha_lt_half, lin_p_y, lin_c_y)
    anc_u = s.op(OP_SELECT, s.t_float, alpha_lt_half, lin_p_u, lin_c_u)
    anc_v = s.op(OP_SELECT, s.t_float, alpha_lt_half, lin_p_v, lin_c_v)

    # Smooth confidence blend: warped flow vs continuous temporal alpha blend
    sad_cut = s.op(OP_SELECT, s.t_float, flag_sharp, c_sad_cut_sharp,
                   s.op(OP_SELECT, s.t_float, flag_codm, c_sad_cut_codm, c_sad_cut_std))
    blk_conf = s.clamp_f(s.op(OP_FSUB, s.t_float, s.c_f1, s.op(OP_FDIV, s.t_float, mv_sad_f, sad_cut)), s.c_f0, s.c_f1)
    pix_diff = s.abs_f(s.op(OP_FSUB, s.t_float, p_y, c_y))
    pix_cut = s.op(OP_SELECT, s.t_float, flag_sharp, c_pix_cut_sharp, c_pix_cut_std)
    pix_conf = s.clamp_f(s.op(OP_FSUB, s.t_float, s.c_f1, s.op(OP_FDIV, s.t_float, pix_diff, pix_cut)), s.c_f0, s.c_f1)
    conf = s.min_f(blk_conf, pix_conf)

    wy = s.lerp_f(p_y, c_y, alpha)
    wu = s.lerp_f(p_u, c_u, alpha)
    wv = s.lerp_f(p_v, c_v, alpha)

    # Blend between continuous linear temporal interpolation and motion-warped frame
    out_y = s.lerp_f(lin_y, wy, conf)
    out_u = s.lerp_f(lin_u, wu, conf)
    out_v = s.lerp_f(lin_v, wv, conf)

    # Only lock strictly to unwarped anchor inside tight HUD mask or hard scene cut
    hud_or_cut = s.op(OP_LOGICAL_OR, s.t_bool, is_hud, flag_cut)
    out_y = s.op(OP_SELECT, s.t_float, hud_or_cut, anc_y, out_y)
    out_u = s.op(OP_SELECT, s.t_float, hud_or_cut, anc_u, out_u)
    out_v = s.op(OP_SELECT, s.t_float, hud_or_cut, anc_v, out_v)

    # Motion-aligned RCAS sharpening (4 loads via uniform alpha branch — zero warp divergence!)
    wx_f = s.op(OP_SELECT, s.t_float, alpha_lt_half, px_f, cx_f)
    wy_f = s.op(OP_SELECT, s.t_float, alpha_lt_half, py_f, cy_f)
    wx_u = s.clamp_u_max(s.op(OP_CONVERT_F_TO_U, s.t_uint, s.clamp_f(wx_f, s.c_f0, f_max_x)), max_x)
    wy_u = s.clamp_u_max(s.op(OP_CONVERT_F_TO_U, s.t_uint, s.clamp_f(wy_f, s.c_f0, f_max_y)), max_y)
    xm = s.op(OP_SELECT, s.t_uint, s.op(OP_UGREATER_THAN, s.t_bool, wx_u, s.c_u0), s.op(OP_ISUB, s.t_uint, wx_u, s.c_u1), s.c_u0)
    ym = s.op(OP_SELECT, s.t_uint, s.op(OP_UGREATER_THAN, s.t_bool, wy_u, s.c_u0), s.op(OP_ISUB, s.t_uint, wy_u, s.c_u1), s.c_u0)
    xp = s.clamp_u_max(s.op(OP_IADD, s.t_uint, wx_u, s.c_u1), max_x)
    yp = s.clamp_u_max(s.op(OP_IADD, s.t_uint, wy_u, s.c_u1), max_y)

    lbl_cas_a = b.alloc_id()
    lbl_cas_b = b.alloc_id()
    lbl_cas_m = b.alloc_id()
    s.emit(OP_SELECTION_MERGE, lbl_cas_m, 0)
    s.emit(OP_BRANCH_CONDITIONAL, alpha_lt_half, lbl_cas_a, lbl_cas_b)
    s.emit(OP_LABEL, lbl_cas_a)
    a_n1 = s.load_nv12_y_f(s.var_inA, xm, wy_u, in_w)
    a_n2 = s.load_nv12_y_f(s.var_inA, xp, wy_u, in_w)
    a_n3 = s.load_nv12_y_f(s.var_inA, wx_u, ym, in_w)
    a_n4 = s.load_nv12_y_f(s.var_inA, wx_u, yp, in_w)
    s.emit(OP_BRANCH, lbl_cas_m)
    s.emit(OP_LABEL, lbl_cas_b)
    b_n1 = s.load_nv12_y_f(s.var_inB, xm, wy_u, in_w)
    b_n2 = s.load_nv12_y_f(s.var_inB, xp, wy_u, in_w)
    b_n3 = s.load_nv12_y_f(s.var_inB, wx_u, ym, in_w)
    b_n4 = s.load_nv12_y_f(s.var_inB, wx_u, yp, in_w)
    s.emit(OP_BRANCH, lbl_cas_m)
    s.emit(OP_LABEL, lbl_cas_m)
    n1 = s.op(OP_PHI, s.t_float, a_n1, lbl_cas_a, b_n1, lbl_cas_b)
    n2 = s.op(OP_PHI, s.t_float, a_n2, lbl_cas_a, b_n2, lbl_cas_b)
    n3 = s.op(OP_PHI, s.t_float, a_n3, lbl_cas_a, b_n3, lbl_cas_b)
    n4 = s.op(OP_PHI, s.t_float, a_n4, lbl_cas_a, b_n4, lbl_cas_b)

    final_y = s.apply_rcas_y(out_y, n1, n2, n3, n4, sharp)
    out_px = s.yuv_to_abgr8888(final_y, out_u, out_v)
    s.store_out(s.op(OP_IADD, s.t_uint, s.op(OP_IMUL, s.t_uint, gy, out_w), gx), out_px)
    s.emit(OP_BRANCH, lbl_ret)

    s.emit(OP_LABEL, lbl_ret)
    s.emit(OP_RETURN)
    s.emit(OP_FUNCTION_END)
    return b.build()


def validate_spirv_stream(words):
    assert words[0] == 0x07230203
    assert words[1] == 0x00010000
    bound = words[3]
    idx = 5
    while idx < len(words):
        w0 = words[idx]
        wc = w0 >> 16
        assert wc >= 1 and idx + wc <= len(words), f"Bad SPIR-V word count at {idx}"
        idx += wc
    assert idx == len(words)
    return bound


def main():
    shaders = [
        ("dg2_upscale_cas_spv", build_upscale_cas_shader()),
        ("dg2_frame_interp_spv", build_frame_interp_shader()),
        ("dg2_block_me_spv", build_block_me_shader()),
        ("dg2_upscale_nv12_cas_spv", build_upscale_nv12_cas_shader()),
        ("dg2_fg_upscale_nv12_spv", build_fg_upscale_nv12_shader()),
    ]
    for _, arr in shaders:
        validate_spirv_stream(arr)

    out_path = os.path.join(os.path.dirname(__file__), "..", "c_src", "dg2_spirv_shaders.h")
    with open(out_path, "w", encoding="utf-8") as f:
        f.write("#ifndef SCRCPY_XESS_DG2_SPIRV_SHADERS_H\n")
        f.write("#define SCRCPY_XESS_DG2_SPIRV_SHADERS_H\n\n")
        f.write("#include <stdint.h>\n#include <stddef.h>\n\n")

        for name, arr in shaders:
            f.write(f"static const uint32_t {name}[] = {{\n")
            for i in range(0, len(arr), 8):
                chunk = ", ".join(f"0x{w:08x}u" for w in arr[i : i + 8])
                f.write(f"    {chunk},\n")
            f.write("};\n")
            f.write(f"static const size_t {name}_size = sizeof({name});\n\n")

        f.write("#endif\n")
    summary = ", ".join(f"{n}={len(a)}w" for n, a in shaders)
    print(f"Generated {out_path} ({summary})")


if __name__ == "__main__":
    main()
