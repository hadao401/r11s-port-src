#!/usr/bin/env python3
"""Isolate "render + read back" on the r11s GPU, without mutter in the way.

Renders the same solid colour twice - once into the default (pbuffer) surface,
once into an offscreen FBO/renderbuffer - and reads each back with glReadPixels.
If the FBO readback comes out black while the pbuffer is correct, mutter's
offscreen paths (screenshots, background cache) are hitting a driver bug, not a
compositor bug.

Run on the phone:  python3 fbotest.py [width] [height]
"""
import ctypes
import ctypes.util
import os
import sys

egl = ctypes.CDLL("libEGL.so.1")
gles = ctypes.CDLL("libGLESv2.so.2")

# --- EGL constants -----------------------------------------------------------
EGL_DEFAULT_DISPLAY = ctypes.c_void_p(0)
EGL_OPENGL_ES_API = 0x30A0
EGL_SURFACE_TYPE = 0x3033
EGL_PBUFFER_BIT = 0x0001
EGL_RENDERABLE_TYPE = 0x3040
EGL_OPENGL_ES2_BIT = 0x0004
EGL_OPENGL_ES3_BIT = 0x0040
EGL_NONE = 0x3038
EGL_WIDTH = 0x3057
EGL_HEIGHT = 0x3056
EGL_CONTEXT_CLIENT_VERSION = 0x3098

# --- GL constants ------------------------------------------------------------
GL_RENDERER = 0x1F01
GL_VERSION = 0x1F02
GL_VENDOR = 0x1F00
GL_FRAMEBUFFER = 0x8D40
GL_RENDERBUFFER = 0x8D41
GL_COLOR_ATTACHMENT0 = 0x8CE0
GL_RGBA8 = 0x8058
GL_COLOR_BUFFER_BIT = 0x4000
GL_RGBA = 0x1908
GL_UNSIGNED_BYTE = 0x1401
GL_FRAMEBUFFER_COMPLETE = 0x8CD5
GL_TEXTURE_2D = 0x0DE1
GL_TEXTURE0 = 0x84C0
GL_RGBA8_TEX = 0x8058
GL_FRAMEBUFFER_BINDING = 0x8CA6
GL_TEXTURE_MIN_FILTER = 0x2801
GL_TEXTURE_MAG_FILTER = 0x2800
GL_LINEAR = 0x2601


def setup_egl_gbm(w, h, node="/dev/dri/renderD128"):
    """Surfaceless EGL context on the DRM device (no compositor in the way)."""
    gbm = ctypes.CDLL("libgbm.so.1")
    gbm.gbm_create_device.restype = ctypes.c_void_p
    gbm.gbm_create_device.argtypes = [ctypes.c_int]
    fd = os.open(node, os.O_RDWR)
    dev = gbm.gbm_create_device(fd)
    if not dev:
        raise SystemExit("gbm_create_device failed on %s" % node)

    EGL_PLATFORM_GBM_KHR = 0x31D7
    egl.eglGetProcAddress.restype = ctypes.c_void_p
    egl.eglGetProcAddress.argtypes = [ctypes.c_char_p]
    addr = egl.eglGetProcAddress(b"eglGetPlatformDisplayEXT")
    if not addr:
        raise SystemExit("no eglGetPlatformDisplayEXT")
    get_platform_display = ctypes.CFUNCTYPE(ctypes.c_void_p, ctypes.c_uint,
                                            ctypes.c_void_p,
                                            ctypes.POINTER(ctypes.c_int))(addr)
    dpy = get_platform_display(EGL_PLATFORM_GBM_KHR, ctypes.c_void_p(dev), None)
    if not dpy:
        raise SystemExit("eglGetPlatformDisplayEXT failed (errno 0x%x)" % egl.eglGetError())
    major = ctypes.c_int()
    minor = ctypes.c_int()
    if not egl.eglInitialize(ctypes.c_void_p(dpy), ctypes.byref(major), ctypes.byref(minor)):
        raise SystemExit("eglInitialize failed (errno 0x%x)" % egl.eglGetError())
    print("EGL %d.%d on %s (gbm platform)" % (major.value, minor.value, node))
    egl.eglBindAPI(EGL_OPENGL_ES_API)

    attribs = (ctypes.c_int * 7)(
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT | EGL_OPENGL_ES3_BIT,
        0x3024, 8, 0x3023, 8, EGL_NONE)
    cfg = ctypes.c_void_p()
    ncfg = ctypes.c_int()
    if not egl.eglChooseConfig(ctypes.c_void_p(dpy), attribs, ctypes.byref(cfg), 1,
                               ctypes.byref(ncfg)) or ncfg.value < 1:
        raise SystemExit("eglChooseConfig failed (errno 0x%x)" % egl.eglGetError())

    for ver in (3, 2):
        ctx_attribs = (ctypes.c_int * 3)(EGL_CONTEXT_CLIENT_VERSION, ver, EGL_NONE)
        egl.eglCreateContext.restype = ctypes.c_void_p
        egl.eglCreateContext.argtypes = [ctypes.c_void_p, ctypes.c_void_p,
                                         ctypes.c_void_p, ctypes.POINTER(ctypes.c_int)]
        ctx = egl.eglCreateContext(ctypes.c_void_p(dpy), cfg, None, ctx_attribs)
        if ctx:
            break
    if not ctx:
        raise SystemExit("eglCreateContext failed (errno 0x%x)" % egl.eglGetError())
    if not egl.eglMakeCurrent(ctypes.c_void_p(dpy), None, None, ctypes.c_void_p(ctx)):
        raise SystemExit("eglMakeCurrent(surfaceless) failed (errno 0x%x)" % egl.eglGetError())
    return dpy, None, ctx


def setup_egl(w, h):
    egl.eglGetDisplay.restype = ctypes.c_void_p
    egl.eglGetDisplay.argtypes = [ctypes.c_void_p]
    dpy = egl.eglGetDisplay(EGL_DEFAULT_DISPLAY)
    if not dpy:
        raise SystemExit("eglGetDisplay failed")

    major = ctypes.c_int()
    minor = ctypes.c_int()
    if not egl.eglInitialize(ctypes.c_void_p(dpy), ctypes.byref(major), ctypes.byref(minor)):
        raise SystemExit("eglInitialize failed (errno 0x%x)" % egl.eglGetError())
    print("EGL %d.%d" % (major.value, minor.value))

    if not egl.eglBindAPI(EGL_OPENGL_ES_API):
        raise SystemExit("eglBindAPI failed")

    attribs = (ctypes.c_int * 15)(
        EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT | EGL_OPENGL_ES3_BIT,
        0x3024, 8,   # EGL_RED_SIZE
        0x3023, 8,   # EGL_GREEN_SIZE
        0x3022, 8,   # EGL_BLUE_SIZE
        0x3021, 8,   # EGL_ALPHA_SIZE
        EGL_NONE,
    )
    cfg = ctypes.c_void_p()
    ncfg = ctypes.c_int()
    if not egl.eglChooseConfig(ctypes.c_void_p(dpy), attribs, ctypes.byref(cfg), 1,
                               ctypes.byref(ncfg)) or ncfg.value < 1:
        raise SystemExit("eglChooseConfig failed (errno 0x%x)" % egl.eglGetError())

    pb = (ctypes.c_int * 5)(EGL_WIDTH, w, EGL_HEIGHT, h, EGL_NONE)
    egl.eglCreatePbufferSurface.restype = ctypes.c_void_p
    egl.eglCreatePbufferSurface.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.POINTER(ctypes.c_int)]
    surf = egl.eglCreatePbufferSurface(ctypes.c_void_p(dpy), cfg, pb)
    if not surf:
        raise SystemExit("eglCreatePbufferSurface failed (errno 0x%x)" % egl.eglGetError())

    ctx_attribs = (ctypes.c_int * 3)(EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE)
    egl.eglCreateContext.restype = ctypes.c_void_p
    egl.eglCreateContext.argtypes = [ctypes.c_void_p, ctypes.c_void_p,
                                     ctypes.c_void_p, ctypes.POINTER(ctypes.c_int)]
    ctx = egl.eglCreateContext(ctypes.c_void_p(dpy), cfg, None, ctx_attribs)
    if not ctx:
        ctx_attribs = (ctypes.c_int * 3)(EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE)
        ctx = egl.eglCreateContext(ctypes.c_void_p(dpy), cfg, None, ctx_attribs)
    if not ctx:
        raise SystemExit("eglCreateContext failed (errno 0x%x)" % egl.eglGetError())

    if not egl.eglMakeCurrent(ctypes.c_void_p(dpy), ctypes.c_void_p(surf),
                              ctypes.c_void_p(surf), ctypes.c_void_p(ctx)):
        raise SystemExit("eglMakeCurrent failed (errno 0x%x)" % egl.eglGetError())
    return dpy, surf, ctx


def gl_str(name):
    gles.glGetString.restype = ctypes.c_char_p
    gles.glGetString.argtypes = [ctypes.c_uint]
    v = gles.glGetString(name)
    return v.decode() if v else "?"


def clear_and_read(w, h, label):
    gles.glViewport(0, 0, w, h)
    gles.glClearColor.argtypes = [ctypes.c_float] * 4
    gles.glClearColor(1.0, 0.0, 0.0, 1.0)          # pure red
    gles.glClear(GL_COLOR_BUFFER_BIT)
    gles.glFinish()
    buf = (ctypes.c_ubyte * 4)()
    gles.glReadPixels(1, 1, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, buf)
    px = tuple(buf[i] for i in range(4))
    print("   %-28s glReadPixels = %s %s" % (label, px,
          "OK" if px[0] > 200 and px[1] < 50 else "*** WRONG (expected ~(255,0,0,255)) ***"))
    return px


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    w = int(args[0]) if len(args) > 0 else 256
    h = int(args[1]) if len(args) > 1 else 256
    if "--gbm" in sys.argv:
        node = "/dev/dri/renderD128"
        for a in sys.argv:
            if a.startswith("--node="):
                node = a.split("=", 1)[1]
        setup_egl_gbm(w, h, node)
    else:
        setup_egl(w, h)
    print("GL_VENDOR   :", gl_str(GL_VENDOR))
    print("GL_RENDERER :", gl_str(GL_RENDERER))
    print("GL_VERSION  :", gl_str(GL_VERSION))

    have_pbuffer = "--gbm" not in sys.argv
    if have_pbuffer:
        print("[1] default framebuffer (pbuffer)")
        clear_and_read(w, h, "pbuffer")
    else:
        print("[1] skipped (surfaceless context has no default framebuffer)")

    print("[2] offscreen FBO with a renderbuffer attachment")
    fbo = ctypes.c_uint()
    rbo = ctypes.c_uint()
    gles.glGenFramebuffers(1, ctypes.byref(fbo))
    gles.glBindFramebuffer(GL_FRAMEBUFFER, fbo)
    gles.glGenRenderbuffers(1, ctypes.byref(rbo))
    gles.glBindRenderbuffer(GL_RENDERBUFFER, rbo)
    gles.glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, w, h)
    gles.glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                                   GL_RENDERBUFFER, rbo)
    status = gles.glCheckFramebufferStatus(GL_FRAMEBUFFER)
    print("   framebuffer status = 0x%x %s" % (status,
          "COMPLETE" if status == GL_FRAMEBUFFER_COMPLETE else "*** INCOMPLETE ***"))
    clear_and_read(w, h, "FBO/renderbuffer")

    print("[3] offscreen FBO with a texture attachment")
    tex = ctypes.c_uint()
    fbo2 = ctypes.c_uint()
    gles.glGenTextures(1, ctypes.byref(tex))
    gles.glBindTexture(GL_TEXTURE_2D, tex)
    gles.glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA,
                      GL_UNSIGNED_BYTE, None)
    gles.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR)
    gles.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR)
    gles.glGenFramebuffers(1, ctypes.byref(fbo2))
    gles.glBindFramebuffer(GL_FRAMEBUFFER, fbo2)
    gles.glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                                GL_TEXTURE_2D, tex, 0)
    status = gles.glCheckFramebufferStatus(GL_FRAMEBUFFER)
    print("   framebuffer status = 0x%x %s" % (status,
          "COMPLETE" if status == GL_FRAMEBUFFER_COMPLETE else "*** INCOMPLETE ***"))
    clear_and_read(w, h, "FBO/texture")

    if have_pbuffer:
        print("[4] back to the default framebuffer, read again")
        gles.glBindFramebuffer(GL_FRAMEBUFFER, 0)
        clear_and_read(w, h, "pbuffer (again)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
