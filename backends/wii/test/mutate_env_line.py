"""Hand mutants of the env-line reader (nx_env_line.h, nx_wii_load_env, nx_remote_env_value): each is built with the two
platform C tests and must fail them. 18/18 killed after the review fixes; 19 with the byte-order-mark rule. Run: python3 test/mutate_env_line.py (needs clang)."""
import subprocess,tempfile,shutil,pathlib,sys
W=pathlib.Path(__file__).resolve().parent.parent  # backends/wii
S=W/'platform/switch/src'
M=[('nx_env_line.h','#define NX_ENV_LINE_MAX (64 << 10)','#define NX_ENV_LINE_MAX 512'),
   ('nx_env_line.h','      *cut = 1;\n','\n'),
   ('nx_env_line.h','      continue;\n    }\n    if ((size_t)length','      break;\n    }\n    if ((size_t)length'),
   ('nx_env_line.h',"      if (next == '\\n' || next == EOF) break;","      if (next == '\\n') break;"),
   ('nx_env_line.h',"      if (next == '\\n' || next == EOF) break;","      if (next == EOF) break;"),
   ('nx_env_line.h',"      ungetc(next, file);","      ;"),
   ('nx_env_line.h',"    if (c == '\\r') {","    if (0) {"),
   ('nx_env_line.h','  if (!any) return -1;','  if (!any && 0) return -1;'),
   ('nx_env_line.h','    if (length >= NX_ENV_LINE_MAX - 1) {','    if (length >= NX_ENV_LINE_MAX - 2) {'),
   ('nx_env_line.h','    if (length >= NX_ENV_LINE_MAX - 1) {','    if (length > NX_ENV_LINE_MAX - 1) {'),
   ('nx_env_line.h',"    if (c == '\\n') break;","    if (c == '\\n') continue;"),
   ('nx_env_line.h','      if (grown > NX_ENV_LINE_MAX) grown = NX_ENV_LINE_MAX;','      if (grown > 1024) grown = 1024;'),
   ('nx_portable.c','  if (cut) {  //','  if (0) {  //'),
   ('nx_portable.c','    cuts++;','    ;'),
   ('nx_portable.c','    number++;','    ;'),
   ('nx_portable.c','if (!strncmp(start, "\\xef\\xbb\\xbf", 3)) start += 3;','if (0) start += 3;'),
   ('nx_remote_logic.c','    if (cut || strlen(value) + 1 > size) found = -1;','    if (cut) found = -1;'),
   ('nx_remote_logic.c','    if (cut || strlen(value) + 1 > size) found = -1;','    if (cut || strlen(value) > size) found = -1;'),
   ('nx_remote_logic.c','    break;\n  }\n  free(line);','    \n  }\n  free(line);'),
]
def run(src):
    with tempfile.TemporaryDirectory() as d:
        d=pathlib.Path(d); sd=d/'platform/switch/src'; shutil.copytree(S,sd); (d/'recomp').symlink_to(W/'recomp')
        ok=True
        for test,files in (('test/c/test_switch_platform.c',['nx_portable.c']),('test/c/test_switch_remote.c',['nx_remote_logic.c'])):
            src_t=W/test; (d/'test/c').mkdir(parents=True,exist_ok=True); t=d/test
            txt=src_t.read_text()
            t.write_text(txt)
            r=subprocess.run(['clang','-w','-O1',f'-I{sd}',f'-I{W}/recomp/runtime',f'-I{W}/test',str(t)]+[str(sd/f) for f in files]+['-o',str(d/'p')],capture_output=True,text=True)
            if r.returncode: return 'compile-fail'
            try: r=subprocess.run([str(d/'p'),str(d)],capture_output=True,text=True,timeout=20)
            except subprocess.TimeoutExpired: return 'killed(timeout)'
            if r.returncode or 'all passed' not in r.stdout: return 'killed'
        return 'passes'
control=run(None); print('control (must pass):', control)
bad=control!='passes'
for f,a,b in M:
    p=S/f; orig=p.read_text(); assert orig.count(a)>=1,(f,a)
    p.write_text(orig.replace(a,b,1))
    try:
        r=run(None); print(f, repr(a[:50]), '->', repr(b[:40]), 'SURVIVED' if r=='passes' else r); bad|=r=='passes'
    finally: p.write_text(orig)
sys.exit(1 if bad else 0)
