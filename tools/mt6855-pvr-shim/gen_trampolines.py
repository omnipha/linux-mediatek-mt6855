#!/usr/bin/env python3
"""Generate AArch64 PLT-style tail-call trampolines and GNU version scripts
for the minimal Bionic-to-glibc compatibility shim on MT6855 (PowerVR DDK 1.15).
"""
import os

OUT_DIR = os.path.dirname(os.path.abspath(__file__))

# Symbols implemented in C/asm inside shim_libc.c / setjmp_aarch64.S (NOT auto-forwarded)
CUSTOM_LIBC = {
    "__errno", "__gnu_strerror_r", "__open_2", "__assert2",
    "__memcpy_chk", "__memset_chk", "__strcpy_chk", "__strncpy_chk",
    "__strncpy_chk2", "__strlcpy_chk", "__strlen_chk", "__strchr_chk",
    "__strrchr_chk", "__read_chk", "__write_chk", "__vsnprintf_chk",
    "__vsprintf_chk", "__system_property_get", "android_set_abort_message",
    "pthread_mutex_init", "pthread_mutex_destroy", "pthread_mutex_lock",
    "pthread_mutex_trylock", "pthread_mutex_unlock",
    "pthread_mutexattr_init", "pthread_mutexattr_destroy", "pthread_mutexattr_settype",
    "pthread_cond_init", "pthread_cond_destroy", "pthread_cond_wait",
    "pthread_cond_timedwait", "pthread_cond_signal", "pthread_cond_broadcast",
    "pthread_rwlock_init", "pthread_rwlock_destroy", "pthread_rwlock_rdlock",
    "pthread_rwlock_wrlock", "pthread_rwlock_unlock",
    "pthread_create", "pthread_sigmask",
    "sigemptyset", "sigfillset", "sigaction",
    "sysconf", "setjmp", "longjmp", "lseek64", "newlocale",
    "posix_spawn", "posix_spawn_file_actions_init",
    "posix_spawn_file_actions_destroy", "posix_spawn_file_actions_adddup2",
    "posix_spawn_file_actions_addopen",
    "stdout", "stderr", "stdin", "environ",
}

LIBC_LIBC = [
    "__assert2", "__ctype_get_mb_cur_max", "__cxa_atexit", "__cxa_finalize",
    "__cxa_thread_atexit_impl", "__errno", "__gnu_strerror_r", "__memcpy_chk",
    "__memset_chk", "__open_2", "__read_chk", "__register_atfork",
    "__stack_chk_fail", "__strchr_chk", "__strcpy_chk", "__strlcpy_chk",
    "__strlen_chk", "__strncpy_chk", "__strncpy_chk2", "__strrchr_chk",
    "__system_property_get", "__vsnprintf_chk", "__vsprintf_chk", "_exit",
    "abort", "accept", "access", "alarm", "android_set_abort_message",
    "arc4random", "atof", "atoi", "bind", "btowc", "calloc", "chdir",
    "clock_gettime", "clock_nanosleep", "close", "closedir", "closelog",
    "connect", "dup", "dup2", "environ", "execv", "execve", "exit", "fchmod",
    "fchmodat", "fclose", "fcntl", "fdopendir", "feof", "fflush", "fgets",
    "fopen", "fork", "fprintf", "fputc", "fputwc", "fread", "free",
    "freelocale", "fseek", "fseeko", "fstat", "ftell", "ftello", "ftruncate",
    "fwrite", "getauxval", "getc", "getcwd", "getenv", "getpagesize",
    "getpid", "getppid", "getrlimit", "getrusage", "getsockopt", "gettid",
    "gettimeofday", "getuid", "getwc", "ioctl", "isalnum", "isalpha",
    "isatty", "islower", "isspace", "isupper", "iswalpha_l", "iswblank_l",
    "iswcntrl_l", "iswdigit_l", "iswlower_l", "iswprint_l", "iswpunct_l",
    "iswspace_l", "iswupper_l", "iswxdigit_l", "kill", "ldexp", "ldiv",
    "link", "listen", "localeconv", "localtime_r", "longjmp", "lseek",
    "lseek64", "lstat", "mallinfo", "malloc", "mbrlen", "mbrtowc",
    "mbsnrtowcs", "mbsrtowcs", "mbtowc", "memchr", "memcmp", "memcpy",
    "memmove", "memset", "mkdir", "mmap", "munmap", "nanosleep", "newlocale",
    "open", "openat", "opendir", "openlog", "pathconf", "pread", "printf",
    "pthread_cond_broadcast", "pthread_cond_destroy", "pthread_cond_init",
    "pthread_cond_signal", "pthread_cond_timedwait", "pthread_cond_wait",
    "pthread_create", "pthread_detach", "pthread_getspecific", "pthread_join",
    "pthread_key_create", "pthread_key_delete", "pthread_mutex_destroy",
    "pthread_mutex_init", "pthread_mutex_lock", "pthread_mutex_trylock",
    "pthread_mutex_unlock", "pthread_mutexattr_destroy",
    "pthread_mutexattr_init", "pthread_mutexattr_settype", "pthread_once",
    "pthread_rwlock_destroy", "pthread_rwlock_init", "pthread_rwlock_rdlock",
    "pthread_rwlock_unlock", "pthread_rwlock_wrlock", "pthread_self",
    "pthread_setspecific", "pthread_sigmask", "puts", "qsort", "read",
    "readdir", "readlink", "realloc", "realpath", "recvmsg", "remove",
    "rename", "sched_setaffinity", "sendfile", "sendmsg", "setjmp",
    "setlocale", "setrlimit", "setsockopt", "sigaction", "sigemptyset",
    "sigfillset", "snprintf", "socket", "sscanf", "stat", "statvfs", "stderr",
    "stdin", "stdout", "strcasecmp", "strcat", "strchr", "strcmp",
    "strcoll_l", "strcpy", "strcspn", "strdup", "strerror", "strftime",
    "strftime_l", "strlen", "strncmp", "strncpy", "strnlen", "strrchr",
    "strsignal", "strstr", "strtod", "strtof", "strtok_r", "strtol",
    "strtold", "strtold_l", "strtoll", "strtoll_l", "strtoul", "strtoull",
    "strtoull_l", "strxfrm_l", "swprintf", "symlink", "syscall", "sysconf",
    "syslog", "time", "tolower", "toupper", "towlower_l", "towupper_l",
    "truncate", "uname", "ungetc", "ungetwc", "unlink", "unlinkat",
    "uselocale", "usleep", "utimensat", "vasprintf", "vfprintf", "vsnprintf",
    "vsprintf", "vsscanf", "wait", "waitpid", "wcrtomb", "wcscoll_l",
    "wcslen", "wcsnrtombs", "wcstod", "wcstof", "wcstol", "wcstold",
    "wcstoll", "wcstoul", "wcstoull", "wcsxfrm_l", "wctob", "wmemchr",
    "wmemcmp", "write",
]
LIBC_N = ["__write_chk"]
LIBC_O = ["strtod_l", "strtof_l"]
LIBC_P = [
    "aligned_alloc", "posix_spawn", "posix_spawn_file_actions_adddup2",
    "posix_spawn_file_actions_addopen", "posix_spawn_file_actions_destroy",
    "posix_spawn_file_actions_init",
]
LIBC_R = [
    "_Unwind_DeleteException", "_Unwind_GetIP",
    "_Unwind_GetLanguageSpecificData", "_Unwind_GetRegionStart",
    "_Unwind_RaiseException", "_Unwind_Resume", "_Unwind_SetGR",
    "_Unwind_SetIP",
]

LIBM_LIBC = [
    "acos", "asin", "atan", "atan2", "cos", "cosh", "exp", "exp2",
    "feclearexcept", "fegetround", "fesetround", "fetestexcept", "fmod",
    "log", "log10", "log2", "log2f", "pow", "sin", "sinh", "tan", "tanh",
]

LIBZ_SYMS = ["compress2", "compressBound", "uncompress"]

GLES2_SYMS = [
    "glActiveShaderProgram", "glActiveTexture", "glAttachShader", "glBeginQuery",
    "glBeginTransformFeedback", "glBindAttribLocation", "glBindBuffer",
    "glBindBufferBase", "glBindBufferRange", "glBindFramebuffer",
    "glBindImageTexture", "glBindProgramPipeline", "glBindRenderbuffer",
    "glBindSampler", "glBindTexture", "glBindTransformFeedback",
    "glBindVertexArray", "glBindVertexBuffer", "glBlendBarrier", "glBlendColor",
    "glBlendEquation", "glBlendEquationSeparate", "glBlendEquationSeparatei",
    "glBlendEquationi", "glBlendFunc", "glBlendFuncSeparate",
    "glBlendFuncSeparatei", "glBlendFunci", "glBlitFramebuffer", "glBufferData",
    "glBufferSubData", "glCheckFramebufferStatus", "glClear", "glClearBufferfi",
    "glClearBufferfv", "glClearBufferiv", "glClearBufferuiv", "glClearColor",
    "glClearDepthf", "glClearStencil", "glClientWaitSync", "glColorMask",
    "glColorMaski", "glCompileShader", "glCompressedTexImage2D",
    "glCompressedTexImage3D", "glCompressedTexSubImage2D",
    "glCompressedTexSubImage3D", "glCopyBufferSubData", "glCopyImageSubData",
    "glCopyTexImage2D", "glCopyTexSubImage2D", "glCopyTexSubImage3D",
    "glCreateProgram", "glCreateShader", "glCreateShaderProgramv", "glCullFace",
    "glDebugMessageCallback", "glDebugMessageControl", "glDebugMessageInsert",
    "glDeleteBuffers", "glDeleteFramebuffers", "glDeleteProgram",
    "glDeleteProgramPipelines", "glDeleteQueries", "glDeleteRenderbuffers",
    "glDeleteSamplers", "glDeleteShader", "glDeleteSync", "glDeleteTextures",
    "glDeleteTransformFeedbacks", "glDeleteVertexArrays", "glDepthFunc",
    "glDepthMask", "glDepthRangef", "glDetachShader", "glDisable",
    "glDisableVertexAttribArray", "glDisablei", "glDispatchCompute",
    "glDispatchComputeIndirect", "glDrawArrays", "glDrawArraysIndirect",
    "glDrawArraysInstanced", "glDrawBuffers", "glDrawElements",
    "glDrawElementsBaseVertex", "glDrawElementsIndirect",
    "glDrawElementsInstanced", "glDrawElementsInstancedBaseVertex",
    "glDrawRangeElements", "glDrawRangeElementsBaseVertex", "glEnable",
    "glEnableVertexAttribArray", "glEnablei", "glEndQuery",
    "glEndTransformFeedback", "glFenceSync", "glFinish", "glFlush",
    "glFlushMappedBufferRange", "glFramebufferParameteri",
    "glFramebufferRenderbuffer", "glFramebufferTexture",
    "glFramebufferTexture2D", "glFramebufferTextureLayer", "glFrontFace",
    "glGenBuffers", "glGenFramebuffers", "glGenProgramPipelines", "glGenQueries",
    "glGenRenderbuffers", "glGenSamplers", "glGenTextures",
    "glGenTransformFeedbacks", "glGenVertexArrays", "glGenerateMipmap",
    "glGetActiveAttrib", "glGetActiveUniform", "glGetActiveUniformBlockName",
    "glGetActiveUniformBlockiv", "glGetActiveUniformsiv", "glGetAttachedShaders",
    "glGetAttribLocation", "glGetBooleani_v", "glGetBooleanv",
    "glGetBufferParameteri64v", "glGetBufferParameteriv",
    "glGetBufferPointerv", "glGetDebugMessageLog", "glGetError", "glGetFloatv",
    "glGetFragDataLocation", "glGetFramebufferAttachmentParameteriv",
    "glGetFramebufferParameteriv", "glGetGraphicsResetStatus",
    "glGetInteger64i_v", "glGetInteger64v", "glGetIntegeri_v", "glGetIntegerv",
    "glGetInternalformativ", "glGetMultisamplefv", "glGetObjectLabel",
    "glGetObjectPtrLabel", "glGetPointerv", "glGetProgramBinary",
    "glGetProgramInfoLog", "glGetProgramInterfaceiv",
    "glGetProgramPipelineInfoLog", "glGetProgramPipelineiv",
    "glGetProgramResourceIndex", "glGetProgramResourceLocation",
    "glGetProgramResourceName", "glGetProgramResourceiv", "glGetProgramiv",
    "glGetQueryObjectuiv", "glGetQueryiv", "glGetRenderbufferParameteriv",
    "glGetSamplerParameterIiv", "glGetSamplerParameterIuiv",
    "glGetSamplerParameterfv", "glGetSamplerParameteriv", "glGetShaderInfoLog",
    "glGetShaderPrecisionFormat", "glGetShaderSource", "glGetShaderiv",
    "glGetString", "glGetStringi", "glGetSynciv", "glGetTexLevelParameterfv",
    "glGetTexLevelParameteriv", "glGetTexParameterIiv", "glGetTexParameterIuiv",
    "glGetTexParameterfv", "glGetTexParameteriv", "glGetTransformFeedbackVarying",
    "glGetUniformBlockIndex", "glGetUniformIndices", "glGetUniformLocation",
    "glGetUniformfv", "glGetUniformiv", "glGetUniformuiv",
    "glGetVertexAttribIiv", "glGetVertexAttribIuiv", "glGetVertexAttribPointerv",
    "glGetVertexAttribfv", "glGetVertexAttribiv", "glGetnUniformfv",
    "glGetnUniformiv", "glGetnUniformuiv", "glHint", "glInvalidateFramebuffer",
    "glInvalidateSubFramebuffer", "glIsBuffer", "glIsEnabled", "glIsEnabledi",
    "glIsFramebuffer", "glIsProgram", "glIsProgramPipeline", "glIsQuery",
    "glIsRenderbuffer", "glIsSampler", "glIsShader", "glIsSync", "glIsTexture",
    "glIsTransformFeedback", "glIsVertexArray", "glLineWidth", "glLinkProgram",
    "glMapBufferRange", "glMemoryBarrier", "glMemoryBarrierByRegion",
    "glMinSampleShading", "glObjectLabel", "glObjectPtrLabel",
    "glPatchParameteri", "glPauseTransformFeedback", "glPixelStorei",
    "glPolygonOffset", "glPopDebugGroup", "glPrimitiveBoundingBox",
    "glProgramBinary", "glProgramParameteri", "glProgramUniform1f",
    "glProgramUniform1fv", "glProgramUniform1i", "glProgramUniform1iv",
    "glProgramUniform1ui", "glProgramUniform1uiv", "glProgramUniform2f",
    "glProgramUniform2fv", "glProgramUniform2i", "glProgramUniform2iv",
    "glProgramUniform2ui", "glProgramUniform2uiv", "glProgramUniform3f",
    "glProgramUniform3fv", "glProgramUniform3i", "glProgramUniform3iv",
    "glProgramUniform3ui", "glProgramUniform3uiv", "glProgramUniform4f",
    "glProgramUniform4fv", "glProgramUniform4i", "glProgramUniform4iv",
    "glProgramUniform4ui", "glProgramUniform4uiv", "glProgramUniformMatrix2fv",
    "glProgramUniformMatrix2x3fv", "glProgramUniformMatrix2x4fv",
    "glProgramUniformMatrix3fv", "glProgramUniformMatrix3x2fv",
    "glProgramUniformMatrix3x4fv", "glProgramUniformMatrix4fv",
    "glProgramUniformMatrix4x2fv", "glProgramUniformMatrix4x3fv",
    "glPushDebugGroup", "glReadBuffer", "glReadPixels", "glReadnPixels",
    "glReleaseShaderCompiler", "glRenderbufferStorage",
    "glRenderbufferStorageMultisample", "glResumeTransformFeedback",
    "glSampleCoverage", "glSampleMaski", "glSamplerParameterIiv",
    "glSamplerParameterIuiv", "glSamplerParameterf", "glSamplerParameterfv",
    "glSamplerParameteri", "glSamplerParameteriv", "glScissor", "glShaderBinary",
    "glShaderSource", "glStencilFunc", "glStencilFuncSeparate", "glStencilMask",
    "glStencilMaskSeparate", "glStencilOp", "glStencilOpSeparate", "glTexBuffer",
    "glTexBufferRange", "glTexImage2D", "glTexImage3D", "glTexParameterIiv",
    "glTexParameterIuiv", "glTexParameterf", "glTexParameterfv",
    "glTexParameteri", "glTexParameteriv", "glTexStorage2D",
    "glTexStorage2DMultisample", "glTexStorage3D", "glTexStorage3DMultisample",
    "glTexSubImage2D", "glTexSubImage3D", "glTransformFeedbackVaryings",
    "glUniform1f", "glUniform1fv", "glUniform1i", "glUniform1iv", "glUniform1ui",
    "glUniform1uiv", "glUniform2f", "glUniform2fv", "glUniform2i", "glUniform2iv",
    "glUniform2ui", "glUniform2uiv", "glUniform3f", "glUniform3fv", "glUniform3i",
    "glUniform3iv", "glUniform3ui", "glUniform3uiv", "glUniform4f", "glUniform4fv",
    "glUniform4i", "glUniform4iv", "glUniform4ui", "glUniform4uiv",
    "glUniformBlockBinding", "glUniformMatrix2fv", "glUniformMatrix2x3fv",
    "glUniformMatrix2x4fv", "glUniformMatrix3fv", "glUniformMatrix3x2fv",
    "glUniformMatrix3x4fv", "glUniformMatrix4fv", "glUniformMatrix4x2fv",
    "glUniformMatrix4x3fv", "glUnmapBuffer", "glUseProgram", "glUseProgramStages",
    "glValidateProgram", "glValidateProgramPipeline", "glVertexAttrib1f",
    "glVertexAttrib1fv", "glVertexAttrib2f", "glVertexAttrib2fv",
    "glVertexAttrib3f", "glVertexAttrib3fv", "glVertexAttrib4f",
    "glVertexAttrib4fv", "glVertexAttribBinding", "glVertexAttribDivisor",
    "glVertexAttribFormat", "glVertexAttribI4i", "glVertexAttribI4iv",
    "glVertexAttribI4ui", "glVertexAttribI4uiv", "glVertexAttribIFormat",
    "glVertexAttribIPointer", "glVertexAttribPointer", "glVertexBindingDivisor",
    "glViewport", "glWaitSync",
]

def emit_trampolines(prefix, syms, asm_path, hdr_path, lib_idx_fn):
    lines_s = [
        f"/* Auto-generated AArch64 tail-call trampolines for {prefix} */",
        ".text",
        f".extern {prefix}_fn_table",
    ]
    names = []
    for i, s in enumerate(syms):
        names.append((s, lib_idx_fn(s)))
        off = i * 8
        lines_s.extend([
            ".p2align 2",
            f".global {s}",
            f".type {s}, %function",
            f"{s}:",
            f"    adrp x16, {prefix}_fn_table",
            f"    add  x16, x16, :lo12:{prefix}_fn_table",
            f"    ldr  x16, [x16, #{off}]",
            "    br   x16",
            f".size {s}, . - {s}",
        ])
    with open(asm_path, "w") as f:
        f.write("\n".join(lines_s) + "\n")

    lines_h = [
        f"/* Auto-generated symbol table for {prefix} */",
        f"#define {prefix.upper()}_TRAMP_COUNT {len(names)}",
        f'__attribute__((visibility("hidden"))) void *{prefix}_fn_table[{len(names)}];',
        f"static const struct {{ const char *name; int lib; }} {prefix}_tramp_desc[{len(names)}] = {{",
    ]
    for s, lidx in names:
        lines_h.append(f'    {{ "{s}", {lidx} }},')
    lines_h.append("};")
    with open(hdr_path, "w") as f:
        f.write("\n".join(lines_h) + "\n")

# Generate libc trampolines (lib 0 = libc.so.6, lib 1 = libm.so.6, lib 2 = libgcc_s.so.1)
all_libc_fwd = sorted(
    (set(LIBC_LIBC) | set(LIBC_N) | set(LIBC_O) | set(LIBC_P) | set(LIBC_R))
    - CUSTOM_LIBC
)
def libc_lib_idx(s):
    if s.startswith("_Unwind_"):
        return 2
    if s == "ldexp":
        return 1
    return 0

emit_trampolines(
    "bionic_libc", all_libc_fwd,
    os.path.join(OUT_DIR, "gen_libc_tramp.S"),
    os.path.join(OUT_DIR, "gen_libc_tramp.h"),
    libc_lib_idx,
)

# libc.map
with open(os.path.join(OUT_DIR, "gen_libc.map"), "w") as f:
    f.write("LIBC {\n  global:\n")
    for s in sorted(set(LIBC_LIBC)):
        f.write(f"    {s};\n")
    f.write("  local:\n    *;\n};\n\n")
    f.write("LIBC_N {\n  global:\n")
    for s in sorted(set(LIBC_N)):
        f.write(f"    {s};\n")
    f.write("} LIBC;\n\n")
    f.write("LIBC_O {\n  global:\n")
    for s in sorted(set(LIBC_O)):
        f.write(f"    {s};\n")
    f.write("} LIBC_N;\n\n")
    f.write("LIBC_P {\n  global:\n")
    for s in sorted(set(LIBC_P)):
        f.write(f"    {s};\n")
    f.write("} LIBC_O;\n\n")
    f.write("LIBC_R {\n  global:\n")
    for s in sorted(set(LIBC_R)):
        f.write(f"    {s};\n")
    f.write("} LIBC_P;\n")

# Generate libm trampolines + map
emit_trampolines(
    "bionic_libm", sorted(LIBM_LIBC),
    os.path.join(OUT_DIR, "gen_libm_tramp.S"),
    os.path.join(OUT_DIR, "gen_libm_tramp.h"),
    lambda s: 0,
)
with open(os.path.join(OUT_DIR, "gen_libm.map"), "w") as f:
    f.write("LIBC {\n  global:\n")
    for s in sorted(LIBM_LIBC):
        f.write(f"    {s};\n")
    f.write("  local:\n    *;\n};\n")

# Generate libz trampolines
emit_trampolines(
    "bionic_libz", sorted(LIBZ_SYMS),
    os.path.join(OUT_DIR, "gen_libz_tramp.S"),
    os.path.join(OUT_DIR, "gen_libz_tramp.h"),
    lambda s: 0,
)

# Generate glibc-side libGLESv2.so.2 trampolines (all 358 GLES 2.0/3.2 exports)
emit_trampolines(
    "pvr_gles2", sorted(GLES2_SYMS),
    os.path.join(OUT_DIR, "gen_gles2_tramp.S"),
    os.path.join(OUT_DIR, "gen_gles2_tramp.h"),
    lambda s: 0,
)

print(f"Generated trampolines: libc={len(all_libc_fwd)}, libm={len(LIBM_LIBC)}, libz={len(LIBZ_SYMS)}, gles2={len(GLES2_SYMS)}")
