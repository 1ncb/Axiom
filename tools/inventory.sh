#!/usr/bin/env bash
# Axiom — spike S4: PC-side inventory of the Roblox Android x86_64 libraries.
#
# WHAT THIS IS FOR. You run this on your PC against the libraries YOU extracted
# from YOUR APK (never commit them, never upload them anywhere). It answers,
# with no console involved:
#   1. what each library links against (DT_NEEDED);
#   2. which symbols it imports (undefined dynamic symbols), with the gl*
#      imports checked against the OpenGL ES 2.0 function list — every ES3-only
#      function is flagged;
#   3. which Vulkan-related STRINGS it carries ("libVulkan.so", "VK_KHR_*",
#      "vk*"-function names, dlopen targets). Vulkan is loaded with dlopen, so
#      imports alone will NOT show it — the strings scan is the point;
#   4. which engine entry-point names it exports (Java_* and the known
#      engine-driving native* entry points);
#   5. whether the binary contains BMI2, AVX2 or FMA3 instructions, which the
#      PS4's Jaguar CPU cannot execute (SIGILL) — a mnemonic scan of the
#      disassembly, so this can take a minute on libroblox.so.
#
# USAGE
#   tools/inventory.sh <dir-with-extracted-libs> [more dirs or .so files...]
#   tools/inventory.sh /tmp/axiom-libs/lib/x86_64
#
# Input: extracted .so files (e.g. from split_config.x86_64.apk /lib/x86_64/).
# Output: a report file (default docs/S4-inventory-<UTC timestamp>.txt, override
# with S4_OUT=... ) plus a summary on stdout. Read-only: the script never
# writes to or modifies the input files.
#
# Requires: binutils (readelf, nm, objdump, strings), awk, sort, uniq.
#   Debian/Ubuntu: sudo apt-get install binutils
#   macOS: brew install binutils   (then ensure greadelf/nm/objdump on PATH)

set -u

SELF="$(basename "$0")"
die() { echo "$SELF: $*" >&2; exit 2; }

[ "$#" -ge 1 ] || die "usage: $SELF <dir-with-extracted-libs> [more dirs or .so files...]
  example: $SELF /tmp/axiom-libs/lib/x86_64"

# ---------------------------------------------------------------- tools

for t in readelf nm objdump strings awk sort uniq wc grep; do
  command -v "$t" >/dev/null 2>&1 || die "missing tool '$t' (binutils). Install it: sudo apt-get install binutils"
done

# Output location: docs/ by default (results live with the repo, per the spec).
OUT="${S4_OUT:-docs/S4-inventory-$(date -u +%Y%m%d-%H%M%S).txt}"
OUTDIR="$(dirname "$OUT")"
[ -d "$OUTDIR" ] || mkdir -p "$OUTDIR" || die "cannot create output dir $OUTDIR"

# -------------------------------------------------------------- inputs

FILES=""
for arg in "$@"; do
  if [ -f "$arg" ]; then
    case "$arg" in
      *.so|*.so.*|*.oat) FILES="$FILES $arg" ;;
      *.apk|*.xapk|*.apks) die "'$arg' is an APK. Extract the libraries first (unzip it, take lib/x86_64/*.so), then point me at that directory. Never commit or share the APK or its libraries." ;;
      *) die "'$arg': not a .so library" ;;
    esac
  elif [ -d "$arg" ]; then
    found="$(find "$arg" -maxdepth 4 -type f -name '*.so*' 2>/dev/null | sort)"
    [ -n "$found" ] || die "no .so files found under '$arg'"
    FILES="$FILES $found"
  else
    die "'$arg' does not exist"
  fi
done
[ -n "$FILES" ] || die "nothing to scan"

# --------------------------------------------------- OpenGL ES reference list
#
# The ES 2.0 function list (GLES 2.0.25 + the extensions Roblox historically
# used). A gl* import NOT in this list is either an ES3-only function (Jaguar/
# Piglet relevance: Piglet is ES2-class) or an extension entry point loaded
# via eglGetProcAddress — the report labels them and you judge from the name.
ES2_FUNCS="glActiveTexture glAttachShader glBindAttribLocation glBindBuffer
glBindFramebuffer glBindRenderbuffer glBindTexture glBlendColor glBlendEquation
glBlendEquationSeparate glBlendFunc glBlendFuncSeparate glBufferData glBufferSubData
glCheckFramebufferStatus glClear glClearColor glClearDepthf glClearStencil
glColorMask glCompileShader glCompressedTexImage2D glCompressedTexSubImage2D
glCopyTexImage2D glCopyTexSubImage2D glCreateBuffer glCreateFramebuffer
glCreateProgram glCreateRenderbuffer glCreateShader glCreateTexture
glCullFace glDeleteBuffer glDeleteBuffers glDeleteFramebuffer glDeleteFramebuffers
glDeleteProgram glDeleteRenderbuffer glDeleteRenderbuffers glDeleteShader
glDeleteTexture glDeleteTextures glDepthFunc glDepthMask glDepthRangf glDepthRangef
glDetachShader glDisable glDisableVertexAttribArray glDrawArrays glDrawElements
glEnable glEnableVertexAttribArray glFinish glFlush glFramebufferRenderbuffer
glFramebufferTexture2D glFrontFace glGenBuffers glGenFramebuffers glGenRenderbuffers
glGenTextures glGenVertexArraysOES glGenerateMipmap glGetActiveAttrib glGetActiveUniform
glGetAttachedShaders glGetAttribLocation glGetBooleanv glGetBufferParameteriv
glGetError glGetFloatv glGetFramebufferAttachmentParameteriv glGetIntegerv
glGetProgramInfoLog glGetProgramiv glGetRenderbufferParameteriv glGetShaderInfoLog
glGetShaderPrecisionFormat glGetShaderSource glGetShaderiv glGetString glGetTexParameterfv
glGetTexParameteriv glGetUniformfv glGetUniformiv glGetUniformLocation glGetVertexAttribfv
glGetVertexAttribiv glGetVertexAttribPointerv glHint glIsBuffer glIsEnabled glIsFramebuffer
glIsProgram glIsRenderbuffer glIsShader glIsTexture glLineWidth glLinkProgram glPixelStorei
glPolygonOffset glReadPixels glReleaseShaderCompiler glRenderbufferStorage glSampleCoverage
glScissor glShaderBinary glShaderSource glStencilFunc glStencilFuncSeparate glStencilMask
glStencilMaskSeparate glStencilOp glStencilOpSeparate glTexImage2D glTexParameterf
glTexParameterfv glTexParameteri glTexParameteriv glTexSubImage2D glUniform1f glUniform1fv
glUniform1i glUniform1iv glUniform2f glUniform2fv glUniform2i glUniform2iv glUniform3f
glUniform3fv glUniform3i glUniform3iv glUniform4f glUniform4fv glUniform4i glUniform4iv
glUniformMatrix2fv glUniformMatrix3fv glUniformMatrix4fv glUseProgram glValidateProgram
glVertexAttrib1f glVertexAttrib1fv glVertexAttrib2f glVertexAttrib2fv glVertexAttrib3f
glVertexAttrib3fv glVertexAttrib4f glVertexAttrib4fv glVertexAttribPointer glViewport"

# ES3-only functions (ES 3.0 and up) — the ones that matter if the client is
# assumed to run on an ES2-class backend (e.g. Piglet).
ES3_FUNCS="glBindVertexArray glDeleteVertexArrays glGenVertexArrays glIsVertexArray
glDrawArraysInstanced glDrawElementsInstanced glVertexAttribDivisor
glBeginQuery glEndQuery glGetQueryiv glGetQueryObjectuiv glIsQuery glDeleteQueries
glBindBufferBase glBindBufferRange glTransformFeedbackVaryings glGetTransformFeedbackVarying
glBeginTransformFeedback glEndTransformFeedback glPauseTransformFeedback glResumeTransformFeedback
glWaitSync glFenceSync glIsSync glDeleteSync glClientWaitSync glServerWaitSync glGetSynciv
glGetInteger64v glGetInteger64i_v glGetBufferParameteri64v
glTexImage3D glTexSubImage3D glCopyTexSubImage3D glCompressedTexImage3D glCompressedTexSubImage3D
glGenSamplers glDeleteSamplers glIsSampler glBindSampler glSamplerParameteri glSamplerParameteriv
glSamplerParameterf glSamplerParameterfv glSamplerParameterIiv glSamplerParameterIuiv
glGetSamplerParameteriv glGetSamplerParameterfv glGetSamplerParameterIiv glGetSamplerParameterIuiv
glProgramBinary glGetProgramBinary glProvokingVertex
glUniform1ui glUniform2ui glUniform3ui glUniform4ui glUniform1uiv glUniform2uiv glUniform3uiv glUniform4uiv
glUniformMatrix2x3fv glUniformMatrix3x2fv glUniformMatrix2x4fv glUniformMatrix4x2fv
glUniformMatrix3x4fv glUniformMatrix4x3fv
glClearBufferiv glClearBufferuiv glClearBufferfv glClearBufferfi
glGetStringi glGetInternalformativ glRenderbufferStorageMultisample glTexStorage2D glTexStorage3D
glGetMultisamplefv glSampleMaski glInvalidateFramebuffer glInvalidateSubFramebuffer
glGetProgramBinary glGetFragDataLocation glBindFragDataLocationIndexed
glMapBufferRange glUnmapBuffer glFlushMappedBufferRange
glDrawBuffers glReadBuffer glCopyBufferSubData glGetUniformBlockIndex glUniformBlockBinding
glGetActiveUniformBlockiv glGetActiveUniformsiv glGetUniformIndices"

# Known engine-driving entry points (PROJECT_SPEC section 4; Cordial's order).
KNOWN_ENTRYPOINTS="initializeNativeCode onSurfaceCreatedNative onSurfaceChangedNative
onSurfaceRedrawNeededNative onSurfaceDestroyedNative onKeyDownNative onKeyUpNative
onTouchEventNative setInputConnectionNative nativeSetFilesDirectory nativeSetCacheDirectory
nativeSetExternalDirectory nativeSetBaseDataDirectories nativeSetAssetPath
nativeSetRobloxVersion nativeSetRobloxChannel nativeSetDeviceInfo nativeAppBridgeSetInitParams
nativePreloadFlagOverrides nativeRetryInit nativeAppBridgeV2InitWithParams
nativeAppBridgeStartLuaAppDM nativeAppBridgeV2StartAppWithParams nativeSetMultipleCookies
nativeSetUserId updateOnSetCookieHandler"

# -------------------------------------------------------------- helpers

section() { printf '\n===================================================================\n%s\n===================================================================\n' "$*" >> "$OUT"; }
line()   { printf '%s\n' "$*" >> "$OUT"; }
run()    { printf '$ %s\n' "$*" >> "$OUT"; "$@" >> "$OUT" 2>&1; }

# ------------------------------------------------------------- per-file scan

ES2_SET="$(printf '%s\n' $ES2_FUNCS | sort -u)"
ES3_SET="$(printf '%s\n' $ES3_FUNCS | sort -u)"
EP_SET="$(printf '%s\n' $KNOWN_ENTRYPOINTS | sort -u)"

GRAND_ES2=0; GRAND_ES3=0; GRAND_VULKAN_STRINGS=0; GRAND_BMI2=0; GRAND_AVX2=0; GRAND_FMA3=0
i=0
for f in $FILES; do
  i=$((i+1))
  section "[$i] FILE: $f"
  line "sha256: $(sha256sum "$f" | awk '{print $1}')"
  line "size:   $(wc -c < "$f") bytes"

  # ELF identity
  section "[$i.1] ELF identity"
  run readelf -h "$f"
  machine="$(readelf -h "$f" 2>/dev/null | awk -F: '/Machine:/{gsub(/^ +/,"",$2); print $2}')"
  [ "$machine" = "Advanced Micro Devices X86-64" ] || line "!! NOT x86-64 (Machine: $machine) — the PS4 guest is x86_64; this library would need translation"

  # DT_NEEDED
  section "[$i.2] DT_NEEDED (dynamic library dependencies)"
  run readelf -d "$f" 2>/dev/null
  needed="$(readelf -d "$f" 2>/dev/null | awk '/NEEDED/{print $5}' | tr -d '[]')"
  line "NEEDED count: $(printf '%s\n' $needed | grep -c . || true)"

  # Undefined dynamic symbols
  section "[$i.3] Undefined dynamic symbols (imports)"
  und="$(nm -D --undefined-only "$f" 2>/dev/null | awk '$1=="U"||$2=="U"{print $NF}' | LC_ALL=C sort -u)"
  total="$(printf '%s\n' "$und" | grep -c . || true)"
  glc="$(printf '%s\n' "$und" | grep -c '^gl' || true)"
  egc="$(printf '%s\n' "$und" | grep -c '^egl' || true)"
  vkc="$(printf '%s\n' "$und" | grep -c '^vk' || true)"
  jnic="$(printf '%s\n' "$und" | grep -c '^\(Java_\|_Z\|__android_log\|AAsset\|ANativeWindow\)' || true)"
  line "total undefined: $total   gl*: $glc   egl*: $egc   vk*(imported): $vkc   android/JNI-ish: $jnic"
  if [ "$vkc" != "0" ]; then
    line "!! vk* functions are IMPORTED (linked), which contradicts the dlopen assumption — record this:"
    printf '%s\n' "$und" | grep '^vk' >> "$OUT"
  fi

  # gl* vs ES2 list
  section "[$i.4] gl* imports checked against the OpenGL ES 2.0 function list"
  es2_hits=""; es3_hits=""; other_hits=""
  while IFS= read -r sym; do
    [ -n "$sym" ] || continue
    if printf '%s\n' "$ES2_SET" | grep -qxF "$sym"; then es2_hits="$es2_hits $sym"
    elif printf '%s\n' "$ES3_SET" | grep -qxF "$sym"; then es3_hits="$es3_hits $sym"
    elif printf '%s' "$sym" | grep -q '^gl[A-Z]'; then other_hits="$other_hits $sym"
    fi
  done <<EOF
$(printf '%s\n' "$und" | grep '^gl[A-Za-z0-9]*$' || true)
EOF
  n2=$(printf '%s' "$es2_hits" | wc -w); n3=$(printf '%s' "$es3_hits" | wc -w); no=$(printf '%s' "$other_hits" | wc -w)
  line "ES2-list functions imported: $n2"
  line "ES3-ONLY functions imported: $n3  -> these CANNOT run on an ES2-class backend (Piglet is ES2-class):"
  for w in $es3_hits; do line "    ES3-ONLY: $w"; done
  line "extension/unknown gl* imports (usually via eglGetProcAddress): $no"
  for w in $other_hits; do line "    gl* other: $w"; done
  GRAND_ES2=$((GRAND_ES2+n2)); GRAND_ES3=$((GRAND_ES3+n3))

  # Vulkan-related strings (dlopen targets, extension names, vk function names)
  section "[$i.5] Vulkan-related strings (Vulkan is dlopen'd; imports will not show it)"
  vklib="$(strings -a "$f" | grep -iE '^libvulkan(\.so|[0-9]*\.so)|Vulkan\.so' | LC_ALL=C sort -u)"
  vkext="$(strings -a "$f" | grep -E '^VK_(KHR|EXT|AMD|ANDROID|GOOGLE|VALVE)_[A-Za-z0-9_]+' | LC_ALL=C sort -u)"
  vkfn="$(strings -a "$f" | grep -E '^vk(Eminate|Enumerate|Create|Destroy|Get|Queue|Cmd|Allocate|Free|Wait|Reset|Bind|Begin|End|Acquire|Present|Flush|Trim|SetDevice|SetDebug|Signal|WaitForFences|RegisterDevice|RegisterInstance)' | LC_ALL=C sort -u)"
  vkmisc="$(strings -a "$f" | grep -iE 'vulkan' | grep -vE '^(VK_|vk[A-Z])' | LC_ALL=C sort -u | head -80)"
  line "libvulkan-ish dlopen target strings: $(printf '%s\n' "$vklib" | grep -c . || true)"
  printf '%s\n' "$vklib" | while IFS= read -r s; do [ -n "$s" ] && line "    dlopen target: $s"; done
  line "VK_* extension/version strings: $(printf '%s\n' "$vkext" | grep -c . || true)"
  printf '%s\n' "$vkext" | head -120 | while IFS= read -r s; do [ -n "$s" ] && line "    $s"; done
  line "vk* function-name strings: $(printf '%s\n' "$vkfn" | grep -c . || true)"
  printf '%s\n' "$vkfn" | head -160 | while IFS= read -r s; do [ -n "$s" ] && line "    $s"; done
  line "other 'vulkan' strings (first 80): $(printf '%s\n' "$vkmisc" | grep -c . || true)"
  printf '%s\n' "$vkmisc" | while IFS= read -r s; do [ -n "$s" ] && line "    $s"; done
  nvs=$(cat <<-EOF
$(printf '%s\n' "$vklib" "$vkext" "$vkfn" | grep -c . || true)
EOF
  )
  GRAND_VULKAN_STRINGS=$((GRAND_VULKAN_STRINGS+nvs))

  # Entry point names (defined dynamic symbols)
  section "[$i.6] Entry points (Java_* exports and the known engine-driving natives)"
  # Strip the ELF symbol-version suffix (e.g. "@@LIBROBLOX") before matching, or
  # every versioned Java_* export misses the known-entry-point comparison.
  jni_exp="$(nm -D --defined-only "$f" 2>/dev/null | awk '$2=="T"||$2=="W"||$3=="T"||$3=="W"{print $NF}' | grep '^Java_' | sed 's/@.*//' | LC_ALL=C sort -u)"
  line "Java_* exports: $(printf '%s\n' "$jni_exp" | grep -c . || true)"
  printf '%s\n' "$jni_exp" | head -100 | while IFS= read -r s; do [ -n "$s" ] && line "    $s"; done
  line "known engine-driving entry points present:"
  found=0
  for ep in $EP_SET; do
    if printf '%s\n' "$jni_exp" | grep -q "^Java_[A-Za-z0-9_]*_${ep}\$\|^Java_[A-Za-z0-9_]*_${ep}___\|$ep\$\|^${ep}\$"; then
      line "    FOUND: $ep"; found=$((found+1))
    fi
  done
  line "    (matched $found of $(printf '%s\n' $EP_SET | wc -l) known names; names may be prefixed by JNI class paths)"
  nat_exp="$(nm -D --defined-only "$f" 2>/dev/null | awk '$2=="T"||$2=="W"||$3=="T"||$3=="W"{print $NF}' | grep -E '^(native|initializeNative|onSurface|onKey|onTouch)' | LC_ALL=C sort -u | head -60)"
  line "other native*/surface entry points (first 60):"
  printf '%s\n' "$nat_exp" | while IFS= read -r s; do [ -n "$s" ] && line "    $s"; done

  # BMI2 / AVX2 / FMA3 disassembly scan
  section "[$i.7] Jaguar-hostile instructions (BMI2 / AVX2 / FMA3) — objdump mnemonic scan"
  line "(Jaguar: no BMI2, no AVX2, no FMA3. Any hit = SIGILL on the PS4 CPU unless emulated, e.g. Cordial's libbadcpu.)"
  bmi2="$(objdump -d "$f" 2>/dev/null | grep -oE '\b(bzhi|mulx|pdep|pext|shlx|shrx|sarx|rorx)\b' | LC_ALL=C sort | uniq -c || true)"
  # AVX2 detection, two passes:
  #  a) mnemonics that ONLY exist in AVX2;
  #  b) integer mnemonics that also exist in AVX1 (128-bit) — require the %ymm
  #     operand on the same line, because Jaguar HAS AVX1 and a bare match
  #     would flag every 128-bit VEX integer instruction as AVX2 (false
  #     positive). %ymm integer ops are exactly the AVX2 addition.
  # One alternation per pass, reused by the extraction grep: S4's first version
  # listed half the mnemonics only in the extraction and undercounted
  # (libroblox: 15,453 instead of 22,529 — docs/S4-avx2-dispatch-20261223.md).
  avx2_only='(vpbroadcast[bdqw]|vperm2i128|vpermd|vpermq|vpermps|vpermpd|vpgatherd[bd]|vpgatherq[bd]|vpsllv[bdq]|vpsrlv[bdq]|vpsravd|vpblendd|vpmaskmov[dq]|vpsadbw|vpcompressd|vpexpandd)'
  avx2_ymm='(vpadd|vpsub|vpmul|vpcmpgt|vpcmpeq|vpavg|vpabs|vpsll|vpsrl|vpsra|vpand|vpor|vpxor|vpalignr|vpshufb|vptest|vpunpck|vpunpckl|vpunpckh|vpacksswb|vpackuswb|vpackssdw|vpackusdw|vphadd|vphsub|vpsign|vpblendvb|vpermil|vround|vextract|vinsert)'
  avx2="$(objdump -d "$f" 2>/dev/null | grep -E "\\b${avx2_only}\\b" | grep -oE "\\b${avx2_only}\\b" | LC_ALL=C sort | uniq -c || true)"
  avx2="$avx2
$(objdump -d "$f" 2>/dev/null | grep -E "\\b${avx2_ymm}[a-z0-9]*[[:space:]].*%ymm" | grep -oE "\\b${avx2_ymm}[a-z0-9]*" | LC_ALL=C sort | uniq -c || true)"
  fma3="$(objdump -d "$f" 2>/dev/null | grep -oE '\b(vfm(add|sub)[123]+(pd|ps|sd|ss)|vfnm(add|sub)[123]+(pd|ps|sd|ss)|vfmsub(add|rev)[123]+(pd|ps|sd|ss)|vfnmsub(add|rev)[123]+(pd|ps|sd|ss))\b' | LC_ALL=C sort | uniq -c || true)"
  b2=$(printf '%s\n' "$bmi2" | awk '{s+=$1} END{print s+0}')
  a2=$(printf '%s\n' "$avx2" | awk '{s+=$1} END{print s+0}')
  f3=$(printf '%s\n' "$fma3" | awk '{s+=$1} END{print s+0}')
  line "BMI2 instruction occurrences:  $b2"
  printf '%s\n' "$bmi2" | while IFS= read -r s; do [ -n "$s" ] && line "    $s"; done
  line "AVX2 instruction occurrences:  $a2"
  printf '%s\n' "$avx2" | while IFS= read -r s; do [ -n "$s" ] && line "    $s"; done
  line "FMA3 instruction occurrences:  $f3"
  printf '%s\n' "$fma3" | while IFS= read -r s; do [ -n "$s" ] && line "    $s"; done
  line "NOTE: mnemonic grep is an approximation (it misses encodings with unusual suffixes and counts every occurrence). A nonzero count is the decision point; zero is strong evidence the CPU can run the binary."
  GRAND_BMI2=$((GRAND_BMI2+b2)); GRAND_AVX2=$((GRAND_AVX2+a2)); GRAND_FMA3=$((GRAND_FMA3+f3))

  # Page size / segment alignment (PS4 SDK mapping granularity is 16 KB)
  section "[$i.8] Segment alignment (PS4 mapping granularity is 0x4000)"
  run readelf -lW "$f"
done

section "SUMMARY across all $i files"
line "ES2-list gl* imports total:            $GRAND_ES2"
line "ES3-ONLY gl* imports total:            $GRAND_ES3   (0 = an ES2-class backend could in principle serve this build; >0 = it cannot)"
line "Vulkan-related strings total:          $GRAND_VULKAN_STRINGS   (0 = no evidence the client even ships a Vulkan path; >0 = list which kinds above)"
line "BMI2 / AVX2 / FMA3 occurrences:        $GRAND_BMI2 / $GRAND_AVX2 / $GRAND_FMA3   (any >0 = Jaguar needs instruction emulation)"
line ""
line "Paste the whole report back into the project (do NOT commit the libraries)."
line "The report contains symbol/string names only — no proprietary code or assets."
echo "$SELF: report written to $OUT"
