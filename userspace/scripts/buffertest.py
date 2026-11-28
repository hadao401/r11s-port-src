#!/usr/bin/env python3
"""Does this driver preserve back-buffer contents, and what does it say about age?

mutter decides how much of the screen to repaint from EGL_EXT_buffer_age: if the
driver claims the buffer still holds a frame from N swaps ago, mutter only paints
the damage accumulated since then.  If the claim is wrong (content was actually
lost), everything that is not repainted every frame - a wallpaper, for instance -
disappears and stays gone.

This program makes a GBM double-buffered surface, exactly like a compositor does:
  frame 1: clear to green, print buffer age, swap
  frame 2: do NOT clear; read the buffer back and see whether the green survived

Run as root:  python3 buffertest.py
"""
import ctypes
import os
import sys

egl = ctypes.CDLL("libEGL.so.1")
gles = ctypes.CDLL("libGLESv2.so.2")
gbm = ctypes.CDLL("libgbm.so.1")

EGL_PLATFORM_GBM_KHR = 0x31D7
EGL_OPENGL_ES_API = 0x30A0
EGL_RENDERABLE_TYPE = 0x3040
EGL_OPENGL_ES2_BIT = 0x0004
EGL_NONE = 0x3038
EGL_CONTEXT_CLIENT_VERSION = 0x3098
EGL_BUFFER_AGE_EXT = 0x313D
EGL_WIDTH = 0x3057
EGL_HEIGHT = 0x3056

GBM_FORMAT_XRGB8888 = 0x34325258
GBM_BO_USE_SCANOUT = 1
GBM_BO_USE_RENDERING = 4

GL_COLOR_BUFFER_BIT = 0x4000
GL_RGBA = 0x1908
GL_UNSIGNED_BYTE = 0x1401


def main():
    W = H = 128
    gbm.gbm_create_device.restype = ctypes.c_void_p
    gbm.gbm_create_device.argtypes = [ctypes.c_int]
    gbm.gbm_surface_create.restype = ctypes.c_void_p
    gbm.gbm_surface_create.argtypes = [ctypes.c_void_p, ctypes.c_uint32, ctypes.c_uint32,
                                       ctypes.c_uint32, ctypes.c_uint32]
    fd = os.open("/dev/dri/renderD128", os.O_RDWR)
    dev = gbm.gbm_create_device(fd)
    if not dev:
        raise SystemExit("gbm_create_device failed")
    surf_gbm = gbm.gbm_surface_create(ctypes.c_void_p(dev), W, H, GBM_FORMAT_XRGB8888,
                                      GBM_BO_USE_SCANOUT | GBM_BO_USE_RENDERING)
    if not surf_gbm:
        raise SystemExit("gbm_surface_create failed")

    egl.eglGetProcAddress.restype = ctypes.c_void_p
    egl.eglGetProcAddress.argtypes = [ctypes.c_char_p]
    gpd = ctypes.CFUNCTYPE(ctypes.c_void_p, ctypes.c_uint, ctypes.c_void_p,
                           ctypes.POINTER(ctypes.c_int))(
        egl.eglGetProcAddress(b"eglGetPlatformDisplayEXT"))
    dpy = gpd(EGL_PLATFORM_GBM_KHR, ctypes.c_void_p(dev), None)
    if not dpy:
        raise SystemExit("eglGetPlatformDisplayEXT failed")
    ma, mi = ctypes.c_int(), ctypes.c_int()
    if not egl.eglInitialize(ctypes.c_void_p(dpy), ctypes.byref(ma), ctypes.byref(mi)):
        raise SystemExit("eglInitialize failed")
    egl.eglBindAPI(EGL_OPENGL_ES_API)

    EGL_SURFACE_TYPE = 0x3033
    EGL_WINDOW_BIT = 0x0004
    cfg_attribs = (ctypes.c_int * 9)(EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
                                     EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
                                     0x3024, 8, 0x3023, 8, EGL_NONE)
    cfg = ctypes.c_void_p()
    n = ctypes.c_int()
    if not egl.eglChooseConfig(ctypes.c_void_p(dpy), cfg_attribs, ctypes.byref(cfg), 1,
                               ctypes.byref(n)) or n.value < 1:
        raise SystemExit("eglChooseConfig failed")

    cwpe = ctypes.CFUNCTYPE(ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p,
                            ctypes.c_void_p, ctypes.POINTER(ctypes.c_int))(
        egl.eglGetProcAddress(b"eglCreatePlatformWindowSurfaceEXT"))
    esurf = cwpe(ctypes.c_void_p(dpy), cfg, ctypes.c_void_p(surf_gbm), None)
    if not esurf:
        raise SystemExit("eglCreatePlatformWindowSurfaceEXT failed (0x%x)" % egl.eglGetError())

    ctx_attribs = (ctypes.c_int * 3)(EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE)
    egl.eglCreateContext.restype = ctypes.c_void_p
    egl.eglCreateContext.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p,
                                     ctypes.POINTER(ctypes.c_int)]
    ctx = egl.eglCreateContext(ctypes.c_void_p(dpy), cfg, None, ctx_attribs)
    if not ctx:
        raise SystemExit("eglCreateContext failed")
    if not egl.eglMakeCurrent(ctypes.c_void_p(dpy), ctypes.c_void_p(esurf),
                              ctypes.c_void_p(esurf), ctypes.c_void_p(ctx)):
        raise SystemExit("eglMakeCurrent failed")

    egl.eglQuerySurface.restype = ctypes.c_int
    egl.eglQuerySurface.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_int,
                                    ctypes.POINTER(ctypes.c_int)]

    def age():
        v = ctypes.c_int()
        egl.eglQuerySurface(ctypes.c_void_p(dpy), ctypes.c_void_p(esurf),
                            EGL_BUFFER_AGE_EXT, ctypes.byref(v))
        return v.value

    def read_pixel(x, y):
        b = (ctypes.c_ubyte * 4)()
        gles.glReadPixels(x, y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, b)
        return tuple(b[i] for i in range(3))

    gles.glViewport(0, 0, W, H)
    gles.glClearColor.argtypes = [ctypes.c_float] * 4

    print("== frame 1: clear to green, swap")
    gles.glClearColor(0.0, 1.0, 0.0, 1.0)
    gles.glClear(GL_COLOR_BUFFER_BIT)
    gles.glFinish()
    print("   before swap: pixel =", read_pixel(64, 64), " buffer_age =", age())
    egl.eglSwapBuffers(ctypes.c_void_p(dpy), ctypes.c_void_p(esurf))

    print("== frame 2: no clear at all, just look at the buffer")
    print("   buffer_age =", age())
    a = read_pixel(64, 64)
    print("   pixel after swap =", a,
          "->", "CONTENT PRESERVED" if a[1] > 200 else "CONTENT LOST (black!)")

    print("== frame 3: paint only a small rectangle, then read a far corner")
    gles.glClearColor(1.0, 0.0, 0.0, 1.0)      # red
    gles.glEnable(0x0C11)                       # GL_SCISSOR_TEST
    gles.glScissor(0, 0, 16, 16)
    gles.glClear(GL_COLOR_BUFFER_BIT)
    gles.glDisable(0x0C11)
    gles.glFinish()
    print("   inside rect =", read_pixel(8, 8), " outside rect =", read_pixel(100, 100),
          " buffer_age =", age())
    egl.eglSwapBuffers(ctypes.c_void_p(dpy), ctypes.c_void_p(esurf))

    print("== frame 4: again, no clear")
    print("   buffer_age =", age(), " pixel(8,8) =", read_pixel(8, 8),
          " pixel(100,100) =", read_pixel(100, 100))
    return 0


if __name__ == "__main__":
    sys.exit(main())
