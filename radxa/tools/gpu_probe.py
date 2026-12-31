# GPU probe: a GLES 3.1 context on the render node with no screen, and a drawing-like job in strips of 32 lines:
# 1280 samples a line in, three filters of 23 taps at each of 720 pixels over 3 lines, 720 x 32 pixels out.
import ctypes as C, os, time, sys
gbm=C.CDLL("libgbm.so.1"); egl=C.CDLL("libEGL.so.1"); gl=C.CDLL("libGLESv2.so.2")
P=C.c_void_p; I=C.c_int; U=C.c_uint
gbm.gbm_create_device.restype=P; egl.eglGetPlatformDisplay.restype=P; egl.eglGetPlatformDisplay.argtypes=[U,P,P]
egl.eglCreateContext.restype=P; egl.eglCreateContext.argtypes=[P,P,P,P]; egl.eglMakeCurrent.argtypes=[P,P,P,P]
egl.eglInitialize.argtypes=[P,P,P]; egl.eglQueryString.restype=C.c_char_p; egl.eglQueryString.argtypes=[P,I]
gl.glGetString.restype=C.c_char_p; gl.glMapBufferRange.restype=P; gl.glMapBufferRange.argtypes=[U,C.c_ssize_t,C.c_ssize_t,U]
gl.glBufferData.argtypes=[U,C.c_ssize_t,P,U]; gl.glBufferSubData.argtypes=[U,C.c_ssize_t,C.c_ssize_t,P]
gl.glFenceSync.restype=P; gl.glClientWaitSync.argtypes=[P,U,C.c_uint64]; gl.glDeleteSync.argtypes=[P]
fd=os.open("/dev/dri/renderD129",os.O_RDWR); d=egl.eglGetPlatformDisplay(0x31D7,gbm.gbm_create_device(fd),None)
a,b=I(),I(); assert egl.eglInitialize(d,C.byref(a),C.byref(b)),hex(egl.eglGetError()); print("EGL",a.value,b.value,egl.eglQueryString(d,0x3053).decode())
egl.eglBindAPI(0x30A0); att=(I*5)(0x3098,3,0x30FB,1,0x3038); c=egl.eglCreateContext(d,None,None,att); assert c,hex(egl.eglGetError())
assert egl.eglMakeCurrent(d,None,None,c)
print(gl.glGetString(0x1F01).decode(),"|",gl.glGetString(0x1F02).decode())
e=gl.glGetString(0x1F03).decode(); print("16-bit floats in shaders:", "shader_explicit_arithmetic_types" in e, "| half float buffers:", "EXT_color_buffer_half_float" in e, "| timer:", "disjoint_timer" in e)
SRC=b"""#version 310 es
precision mediump float; precision highp int;
layout(local_size_x=8,local_size_y=4) in;
layout(std430,binding=0) readonly buffer A{highp uint s[];};
layout(std430,binding=1) writeonly buffer O{highp uint px[];};
uniform mediump float t[36];
mediump vec2 at(int l,int i){return unpackHalf2x16(s[l*640+i]);}
void main(){ivec2 p=ivec2(gl_GlobalInvocationID.xy); int i=(p.x*8)/9; vec3 y=vec3(0);
 for(int l=0;l<3;l++){ for(int k=0;k<12;k++){ mediump vec2 v=at(p.y+l,i+k-6<0?0:min(i+k-6,639)); y+=(v.x+v.y)*vec3(t[k],t[12+k],t[24+k])*(l==1?0.5:0.25);} }
 px[p.y*720+p.x]=packUnorm4x8(vec4(y,1.0));}
"""
def ck(o,g,l,q):
    v=I(); g(o,q,C.byref(v)); 
    if not v.value: b=C.create_string_buffer(4000); l(o,4000,None,b); sys.exit(b.value.decode())
s=gl.glCreateShader(0x91B9); gl.glShaderSource(s,1,C.byref(C.c_char_p(SRC)),None); gl.glCompileShader(s); ck(s,gl.glGetShaderiv,gl.glGetShaderInfoLog,0x8B81)
p=gl.glCreateProgram(); gl.glAttachShader(p,s); gl.glLinkProgram(p); ck(p,gl.glGetProgramiv,gl.glGetProgramInfoLog,0x8B82); gl.glUseProgram(p)
gl.glUniform1fv(gl.glGetUniformLocation(p,b"t"),36,(C.c_float*36)(*[1/12]*36))
def job(L,n,read):
    N=(L+2)*2560; data=bytes(N); dst=C.create_string_buffer(L*2880); bs=(U*8)(); gl.glGenBuffers(8,bs)
    for k in range(4): gl.glBindBuffer(0x90D2,bs[k]); gl.glBufferData(0x90D2,N,None,0x88E0); gl.glBindBuffer(0x90D2,bs[4+k]); gl.glBufferData(0x90D2,L*2880,None,0x88E1)
    ts=[]; c0=time.process_time(); w0=time.time()
    for i in range(n):
        t=time.time(); k=i&3; gl.glBindBufferBase(0x90D2,0,bs[k]); gl.glBufferSubData(0x90D2,0,N,data); gl.glBindBufferBase(0x90D2,1,bs[4+k]); gl.glDispatchCompute(90,L//4,1); gl.glMemoryBarrier(0x200)
        f=gl.glFenceSync(0x9117,0); gl.glClientWaitSync(f,1,10**9); gl.glDeleteSync(f)
        if read: m=gl.glMapBufferRange(0x90D2,0,L*2880,1); C.memmove(dst,m,L*2880); gl.glUnmapBuffer(0x90D2)
        ts.append(time.time()-t)
    w=time.time()-w0; c=time.process_time()-c0; ts.sort(); strips=15625/L
    print("strips of %d lines%s: %.2f ms each in the middle, %.2f at 99 %%; CPU %.2f ms each; for 15625 lines a second: GPU busy %.0f %%, CPU %.0f %% of a core; error %x"%(L,", read back" if read else "",ts[n//2]*1e3,ts[n*99//100]*1e3,c/n*1e3,100*strips*w/n,100*strips*c/n,gl.glGetError()))
for L in (8,32,64,288): job(L,300,False)
job(32,300,True)
