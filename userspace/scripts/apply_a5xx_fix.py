#!/usr/bin/env python3
"""Port of mesa MR 45465 (freedreno/a5xx: reload textures/SSBOs/images after the
program) to the mesa 25.0.7 sources used by Debian 13."""
import sys

path = sys.argv[1]
s = open(path).read()

VERT = "   if (ctx->dirty_shader[PIPE_SHADER_VERTEX] & FD_DIRTY_SHADER_TEX) {"
assert VERT in s, "vertex texture block not found"

s = s.replace(VERT,
"""   /* The program's HLSQ_UPDATE_CNTL write discards state loaded before it
    * that no draw has used yet, so reload it after the program.
    */
   bool reload = dirty & FD_DIRTY_PROG;

   if (reload || (ctx->dirty_shader[PIPE_SHADER_VERTEX] & FD_DIRTY_SHADER_TEX)) {""", 1)

for old, new in [
    ("   if (ctx->dirty_shader[PIPE_SHADER_FRAGMENT] & FD_DIRTY_SHADER_TEX) {",
     "   if (reload || (ctx->dirty_shader[PIPE_SHADER_FRAGMENT] & FD_DIRTY_SHADER_TEX)) {"),
    ("      if (ctx->dirty_shader[PIPE_SHADER_FRAGMENT] & FD_DIRTY_SHADER_SSBO)",
     "      if (reload || (ctx->dirty_shader[PIPE_SHADER_FRAGMENT] & FD_DIRTY_SHADER_SSBO))"),
    ("      if (ctx->dirty_shader[PIPE_SHADER_FRAGMENT] & FD_DIRTY_SHADER_IMAGE)",
     "      if (reload || (ctx->dirty_shader[PIPE_SHADER_FRAGMENT] & FD_DIRTY_SHADER_IMAGE))"),
]:
    assert old in s, old
    s = s.replace(old, new, 1)

open(path, "w").write(s)
print("patched", path)
