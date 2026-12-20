/* keil.c -- writing and updating a Keil µVision 5 project (.uvprojx). See keil.h.
 *
 * The file is XML that µVision writes in a fixed layout. Updating it is done on the text: each <Target>
 * block is found, and only the elements hxide owns are replaced in it, so everything else µVision wrote
 * stays byte for byte. A new file starts from TEMPLATE, the layout µVision 5 writes for an Arm Compiler 6
 * target with no device picked yet. */
#define _XOPEN_SOURCE 700
#define _GNU_SOURCE                  /* memmem */
#include "keil.h"
#include "proj.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* ---- paths ------------------------------------------------------------------------------------- */

/* an absolute path with . and .. taken out */
static char *norm(const char *path) {
    strv parts = { 0 };
    for (const char *c = path; *c;) {
        if (*c == '/') { c++; continue; }
        const char *e = strchr(c, '/');
        size_t n = e ? (size_t)(e - c) : strlen(c);
        char *w = xmalloc(n + 1);
        memcpy(w, c, n); w[n] = 0;
        if (!strcmp(w, ".")) free(w);
        else if (!strcmp(w, "..")) { free(w); if (parts.n) free(parts.v[--parts.n]); }
        else sv_push_own(&parts, w);
        c += n;
    }
    buf b = { 0 };
    for (int i = 0; i < parts.n; i++) buf_addf(&b, "/%s", parts.v[i]);
    if (!b.s) buf_adds(&b, "/");
    sv_free(&parts);
    return b.s;
}

/* `to` (absolute) as µVision writes it relative to the folder `from`: .\src\x.c, ..\lib\y.c */
static char *keil_path(const char *from, const char *to) {
    char *f = norm(from), *t = norm(to);
    size_t common = 0;                       /* the length of the folders both start with */
    for (size_t i = 0;; i++) {
        int fe = !f[i] || f[i] == '/', te = !t[i] || t[i] == '/';
        if (fe && te) { common = i; if (!f[i] || !t[i]) break; continue; }
        if (f[i] != t[i]) break;
    }
    if (!strcmp(f, "/")) common = 0;
    buf b = { 0 };
    for (const char *c = f + common; *c; c++) if (*c == '/') buf_adds(&b, "..\\");
    if (!b.s) buf_adds(&b, ".\\");
    for (const char *c = t + common + (t[common] == '/'); *c; c++) buf_add(&b, *c == '/' ? "\\" : c, 1);
    if (b.n > 1 && b.s[b.n - 1] == '\\') b.s[--b.n] = 0;     /* the folder itself: "." or ".." */
    free(f); free(t);
    return b.s;
}

static char *abs_in(const char *root, const char *rel) { return rel[0] == '/' ? xstrdup(rel) : xprintf("%s/%s", root, rel); }

/* ---- XML text ---------------------------------------------------------------------------------- */

static void add_esc(buf *b, const char *s) {
    for (; *s; s++) {
        if (*s == '&') buf_adds(b, "&amp;");
        else if (*s == '<') buf_adds(b, "&lt;");
        else if (*s == '>') buf_adds(b, "&gt;");
        else if (*s == '"') buf_adds(b, "&quot;");
        else buf_add(b, s, 1);
    }
}

static char *esc(const char *s) { buf b = { 0 }; add_esc(&b, s); if (!b.s) buf_adds(&b, ""); return b.s; }

static const char *find_in(const char *lo, const char *hi, const char *what) {
    return hi > lo ? memmem(lo, (size_t)(hi - lo), what, strlen(what)) : NULL;
}

/* *s with [a, b) replaced by `with` */
static void splice(char **s, size_t a, size_t b, const char *with) {
    size_t n = strlen(*s), w = strlen(with);
    char *t = xmalloc(n - (b - a) + w + 1);
    memcpy(t, *s, a);
    memcpy(t + a, with, w);
    memcpy(t + a + w, *s + b, n - b + 1);
    free(*s);
    *s = t;
}

/* the text inside the first <tag>...</tag> in *s (inside the first <within>...</within>, if given) becomes
   `value` (already escaped); <tag/> works too. 0 ok, -1 if it isn't there. */
static int set_tag(char **s, const char *within, const char *tag, const char *value) {
    const char *lo = *s, *hi = *s + strlen(*s);
    if (within) {
        char o[64], c[64];
        snprintf(o, sizeof o, "<%s>", within);
        snprintf(c, sizeof c, "</%s>", within);
        if (!(lo = find_in(lo, hi, o)) || !(hi = find_in(lo, hi, c))) return -1;
    }
    char open[64], close[64], empty[64];
    snprintf(open, sizeof open, "<%s>", tag);
    snprintf(close, sizeof close, "</%s>", tag);
    snprintf(empty, sizeof empty, "<%s/>", tag);
    const char *o = find_in(lo, hi, open), *c = o ? find_in(o, hi, close) : NULL;
    if (o && c) { splice(s, (size_t)(o - *s) + strlen(open), (size_t)(c - *s), value); return 0; }
    const char *e = find_in(lo, hi, empty);
    if (!e) return -1;
    char *whole = xprintf("%s%s%s", open, value, close);
    splice(s, (size_t)(e - *s), (size_t)(e - *s) + strlen(empty), whole);
    free(whole);
    return 0;
}

/* the text inside the first <tag>...</tag>, unescaped only of nothing: names hxide compares are plain */
static char *get_tag(const char *s, const char *tag) {
    char open[64], close[64];
    snprintf(open, sizeof open, "<%s>", tag);
    snprintf(close, sizeof close, "</%s>", tag);
    const char *o = strstr(s, open), *c = o ? strstr(o, close) : NULL;
    if (!o || !c) return xstrdup("");
    o += strlen(open);
    char *v = xmalloc((size_t)(c - o) + 1);
    memcpy(v, o, (size_t)(c - o));
    v[c - o] = 0;
    return v;
}

/* where the line holding s[at] starts */
static size_t line_start(const char *s, size_t at) { while (at && s[at - 1] != '\n') at--; return at; }

/* ---- one target's settings ----------------------------------------------------------------------- */

typedef struct {
    char *name;
    char *define, *incpath, *misc;      /* escaped, for µVision's C/C++ fields */
    char *groups;                       /* the <Group> elements, indented for <Groups> */
    char *outname;
    int   lib;
} ktarget;

static void note(keil_result *r, char *line) { if (!sv_has(&r->notes, line)) sv_push(&r->notes, line); free(line); }

static const char *dirname_of(const char *rel, char *out, size_t n) {
    const char *slash = strrchr(rel, '/');
    if (!slash) snprintf(out, n, ".");
    else snprintf(out, n, "%.*s", (int)(slash - rel), rel);
    return out;
}

static int file_type(const char *rel) {          /* µVision's: 1 C, 2 assembly, 4 library, 8 C++ */
    if (is_cxx_file(rel)) return 8;
    if (ends_with(rel, ".s") || ends_with(rel, ".S")) return 2;
    if (ends_with(rel, ".a") || ends_with(rel, ".lib")) return 4;
    return 1;
}

static void add_group(buf *b, const char *name, const strv *files, const char *root, const char *outdir) {
    buf_adds(b, "        <Group>\n          <GroupName>");
    add_esc(b, name);
    buf_adds(b, "</GroupName>\n          <Files>\n");
    for (int i = 0; i < files->n; i++) {
        const char *rel = files->v[i];
        const char *base = strrchr(rel, '/') ? strrchr(rel, '/') + 1 : rel;
        char *full = abs_in(root, rel), *kp = keil_path(outdir, full);
        buf_adds(b, "            <File>\n              <FileName>");
        add_esc(b, base);
        buf_addf(b, "</FileName>\n              <FileType>%d</FileType>\n              <FilePath>", file_type(rel));
        add_esc(b, kp);
        buf_adds(b, "</FilePath>\n            </File>\n");
        free(full); free(kp);
    }
    buf_adds(b, "          </Files>\n        </Group>\n");
}

/* the sources (and library files), grouped by folder, the groups in order of their names */
static char *groups_xml(const strv *files, const char *root, const char *outdir, const char *top) {
    strv dirs = { 0 };
    char d[4096];
    for (int i = 0; i < files->n; i++) {
        if (file_type(files->v[i]) == 4) continue;
        dirname_of(files->v[i], d, sizeof d);
        if (!sv_has(&dirs, d)) sv_push(&dirs, d);
    }
    sv_sort(&dirs);
    buf b = { 0 };
    for (int k = 0; k < dirs.n; k++) {
        strv in = { 0 };
        for (int i = 0; i < files->n; i++)
            if (file_type(files->v[i]) != 4 && !strcmp(dirname_of(files->v[i], d, sizeof d), dirs.v[k])) sv_push(&in, files->v[i]);
        add_group(&b, strcmp(dirs.v[k], ".") ? dirs.v[k] : top, &in, root, outdir);
        sv_free(&in);
    }
    strv libs = { 0 };
    for (int i = 0; i < files->n; i++) if (file_type(files->v[i]) == 4) sv_push(&libs, files->v[i]);
    if (libs.n) add_group(&b, "libs", &libs, root, outdir);
    sv_free(&libs);
    sv_free(&dirs);
    if (!b.s) buf_adds(&b, "");
    return b.s;
}

static void join(buf *b, const strv *v, const char *sep) {
    for (int i = 0; i < v->n; i++) { if (i) buf_adds(b, sep); add_esc(b, v->v[i]); }
    if (!b->s) buf_adds(b, "");
}

/* one hxide target, as µVision's fields; 0 ok */
static int load_target(const char *proj_file, const char *target, const char *config, const char *outdir,
                       ktarget *t, keil_result *r, strv *host_libs, char *err, size_t nerr) {
    project q;
    if (proj_load_target(proj_file, target, &q, err, nerr)) return -1;
    const flagset *cfg = proj_config(&q, config);
    if (!cfg) { snprintf(err, nerr, "%s has no config '%s'", q.name, config); proj_free(&q); return -1; }
    memset(t, 0, sizeof *t);
    t->name = xstrdup(target ? target : q.name);
    t->outname = esc(q.output);
    t->lib = !strcmp(q.kind, "lib");
    if (!strcmp(q.kind, "shared")) note(r, xstrdup("kind = shared: µVision makes programs and libraries; exported as a program"));

    strv files = { 0 }, defs = { 0 }, incs = { 0 }, misc = { 0 }, flags = { 0 };
    proj_scan(&q, &files, NULL, NULL);
    sv_append(&files, &q.extern_src);
    int cxx = 0;
    for (int i = 0; i < files.n; i++) cxx |= is_cxx_file(files.v[i]);

    sv_append(&defs, &q.base.defines);
    sv_append(&defs, &cfg->defines);
    for (int i = 0; i < q.incdirs.n; i++) sv_push_own(&incs, abs_in(q.root, q.incdirs.v[i]));
    sv_append(&flags, &q.base.cflags);
    sv_append(&flags, &cfg->cflags);
    for (int i = 0; i < flags.n; i++) {                    /* -D and -I to their own fields */
        const char *f = flags.v[i];
        int two = (!strcmp(f, "-D") || !strcmp(f, "-I")) && i + 1 < flags.n;
        const char *v = two ? flags.v[i + 1] : f + 2;
        if (starts_with(f, "-D")) sv_push(&defs, v);
        else if (starts_with(f, "-I")) sv_push_own(&incs, abs_in(q.root, v));
        else sv_push(&misc, f);
        i += two;
    }
    if (!cxx) sv_push_own(&misc, xprintf("-std=%s", q.std_c));   /* C only: µVision passes it to every file */
    else note(r, xprintf("C and C++ files together: set the language standards (%s, %s) in µVision, "
                         "Options for Target > C/C++ (AC6) > Language C and C++", q.std_c, q.std_cxx));
    if (q.base.cxxflags.n || cfg->cxxflags.n)
        note(r, xstrdup("cxxflags aren't exported: µVision has one set of flags for C and C++ (Misc Controls)"));
    if (q.base.ldflags.n || cfg->ldflags.n)
        note(r, xstrdup("ldflags aren't exported: armlink takes other options; set them in Options for Target > Linker"));
    for (int i = 0; i < q.base.libs.n; i++) {
        const char *l = q.base.libs.v[i];
        if (file_type(l) == 4) sv_push(&files, l);       /* a library file: linked in from the libs group */
        else if (!sv_has(host_libs, l)) sv_push(host_libs, l);
    }

    buf b = { 0 };
    join(&b, &defs, ", ");
    t->define = b.s;
    for (int i = 0; i < incs.n; i++) { char *k = keil_path(outdir, incs.v[i]); free(incs.v[i]); incs.v[i] = k; }
    buf c = { 0 };
    join(&c, &incs, ";");
    t->incpath = c.s;
    buf m = { 0 };
    join(&m, &misc, " ");
    t->misc = m.s;
    t->groups = groups_xml(&files, q.root, outdir, q.name);

    sv_free(&files); sv_free(&defs); sv_free(&incs); sv_free(&misc); sv_free(&flags);
    proj_free(&q);
    return 0;
}

static void ktarget_free(ktarget *t) { free(t->name); free(t->define); free(t->incpath); free(t->misc); free(t->groups); free(t->outname); }

/* ---- a target block ------------------------------------------------------------------------------ */

/* hxide's part of one <Target>...</Target> block */
static void apply(char **blk, const ktarget *t) {
    set_tag(blk, "TargetCommonOption", "OutputName", t->outname);
    set_tag(blk, "TargetCommonOption", "CreateExecutable", t->lib ? "0" : "1");
    set_tag(blk, "TargetCommonOption", "CreateLib", t->lib ? "1" : "0");
    set_tag(blk, "Cads", "MiscControls", t->misc);
    set_tag(blk, "Cads", "Define", t->define);
    set_tag(blk, "Cads", "IncludePath", t->incpath);

    /* the file list: hxide's groups, then the RTE's (::CMSIS, ::Device ...), which µVision manages */
    buf keep = { 0 };
    const char *g0 = strstr(*blk, "<Groups>"), *g1 = g0 ? strstr(g0, "</Groups>") : NULL;
    for (const char *g = g0; g && g1;) {
        const char *s = find_in(g, g1, "<Group>");
        if (!s) break;
        const char *e = find_in(s, g1, "</Group>");
        if (!e) break;
        e += strlen("</Group>");
        if (find_in(s, e, "<GroupName>::")) {
            size_t ls = line_start(*blk, (size_t)(s - *blk));
            buf_add(&keep, *blk + ls, (size_t)(e - (*blk + ls)));
            buf_adds(&keep, "\n");
        }
        g = e;
    }
    char *inner = xprintf("<Groups>\n%s%s      </Groups>", t->groups, keep.s ? keep.s : "");
    if (g0 && g1) splice(blk, (size_t)(g0 - *blk), (size_t)(g1 - *blk) + strlen("</Groups>"), inner);
    else {                                                 /* none yet: before </Target> */
        const char *end = strstr(*blk, "</Target>");
        size_t at = end ? line_start(*blk, (size_t)(end - *blk)) : strlen(*blk);
        char *ins = xprintf("      %s\n", inner);
        splice(blk, at, at, ins);
        free(ins);
    }
    free(inner);
    buf_free(&keep);
}

/* a copy of template block `tpl` named `name`, with its own output folders */
static char *clone_as(const char *tpl, const char *name) {
    char *blk = xstrdup(tpl), *n = esc(name);
    set_tag(&blk, NULL, "TargetName", n);
    char *o = xprintf(".\\Objects\\%s\\", n), *l = xprintf(".\\Listings\\%s\\", n);
    set_tag(&blk, "TargetCommonOption", "OutputDirectory", o);
    set_tag(&blk, "TargetCommonOption", "ListingPath", l);
    free(o); free(l); free(n);
    return blk;
}

/* the RTE components of target `from` are used by `to` too */
static void rte_share(char **s, const char *from, const char *to) {
    char *f = esc(from), *t = esc(to);
    char *pat = xprintf("<targetInfo name=\"%s\"/>", f), *add = xprintf("<targetInfo name=\"%s\"/>", t);
    for (size_t at = 0;;) {
        const char *hit = strstr(*s + at, pat);
        if (!hit) break;
        size_t ls = line_start(*s, (size_t)(hit - *s)), e = (size_t)(hit - *s) + strlen(pat);
        char *ins = xprintf("\n%.*s%s", (int)((size_t)(hit - *s) - ls), *s + ls, add);
        splice(s, e, e, ins);
        at = e + strlen(ins);
        free(ins);
    }
    free(pat); free(add); free(f); free(t);
}

/* ---- the file -------------------------------------------------------------------------------------- */

/* A new project: µVision 5's layout for an Arm Compiler 6 target, the device still to be picked. */
static const char *TEMPLATE =
    "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"no\" ?>\n"
    "<Project xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\" xsi:noNamespaceSchemaLocation=\"project_projx.xsd\">\n"
    "\n"
    "  <SchemaVersion>2.1</SchemaVersion>\n"
    "\n"
    "  <Header>### uVision Project, (C) Keil Software</Header>\n"
    "\n"
    "  <Targets>\n"
    "    <Target>\n"
    "      <TargetName></TargetName>\n"
    "      <ToolsetNumber>0x4</ToolsetNumber>\n"
    "      <ToolsetName>ARM-ADS</ToolsetName>\n"
    "      <uAC6>1</uAC6>\n"
    "      <TargetOption>\n"
    "        <TargetCommonOption>\n"
    "          <Device></Device>\n"
    "          <Vendor></Vendor>\n"
    "          <PackID></PackID>\n"
    "          <PackURL></PackURL>\n"
    "          <Cpu></Cpu>\n"
    "          <FlashUtilSpec></FlashUtilSpec>\n"
    "          <StartupFile></StartupFile>\n"
    "          <FlashDriverDll></FlashDriverDll>\n"
    "          <DeviceId>0</DeviceId>\n"
    "          <RegisterFile></RegisterFile>\n"
    "          <MemoryEnv></MemoryEnv>\n"
    "          <Cmp></Cmp>\n"
    "          <Asm></Asm>\n"
    "          <Linker></Linker>\n"
    "          <OHString></OHString>\n"
    "          <InfinionOptionDll></InfinionOptionDll>\n"
    "          <SLE66CMisc></SLE66CMisc>\n"
    "          <SLE66AMisc></SLE66AMisc>\n"
    "          <SLE66LinkerMisc></SLE66LinkerMisc>\n"
    "          <SFDFile></SFDFile>\n"
    "          <bCustSvd>0</bCustSvd>\n"
    "          <UseEnv>0</UseEnv>\n"
    "          <BinPath></BinPath>\n"
    "          <IncludePath></IncludePath>\n"
    "          <LibPath></LibPath>\n"
    "          <RegisterFilePath></RegisterFilePath>\n"
    "          <DBRegisterFilePath></DBRegisterFilePath>\n"
    "          <TargetStatus>\n"
    "            <Error>0</Error>\n"
    "            <ExitCodeStop>0</ExitCodeStop>\n"
    "            <ButtonStop>0</ButtonStop>\n"
    "            <NotGenerated>0</NotGenerated>\n"
    "            <InvalidFlash>1</InvalidFlash>\n"
    "          </TargetStatus>\n"
    "          <OutputDirectory></OutputDirectory>\n"
    "          <OutputName></OutputName>\n"
    "          <CreateExecutable>1</CreateExecutable>\n"
    "          <CreateLib>0</CreateLib>\n"
    "          <CreateHexFile>1</CreateHexFile>\n"
    "          <DebugInformation>1</DebugInformation>\n"
    "          <BrowseInformation>1</BrowseInformation>\n"
    "          <ListingPath></ListingPath>\n"
    "          <HexFormatSelection>1</HexFormatSelection>\n"
    "          <Merge32K>0</Merge32K>\n"
    "          <CreateBatchFile>0</CreateBatchFile>\n"
    "          <BeforeCompile>\n"
    "            <RunUserProg1>0</RunUserProg1>\n"
    "            <RunUserProg2>0</RunUserProg2>\n"
    "            <UserProg1Name></UserProg1Name>\n"
    "            <UserProg2Name></UserProg2Name>\n"
    "            <UserProg1Dos16Mode>0</UserProg1Dos16Mode>\n"
    "            <UserProg2Dos16Mode>0</UserProg2Dos16Mode>\n"
    "            <nStopU1X>0</nStopU1X>\n"
    "            <nStopU2X>0</nStopU2X>\n"
    "          </BeforeCompile>\n"
    "          <BeforeMake>\n"
    "            <RunUserProg1>0</RunUserProg1>\n"
    "            <RunUserProg2>0</RunUserProg2>\n"
    "            <UserProg1Name></UserProg1Name>\n"
    "            <UserProg2Name></UserProg2Name>\n"
    "            <UserProg1Dos16Mode>0</UserProg1Dos16Mode>\n"
    "            <UserProg2Dos16Mode>0</UserProg2Dos16Mode>\n"
    "            <nStopB1X>0</nStopB1X>\n"
    "            <nStopB2X>0</nStopB2X>\n"
    "          </BeforeMake>\n"
    "          <AfterMake>\n"
    "            <RunUserProg1>0</RunUserProg1>\n"
    "            <RunUserProg2>0</RunUserProg2>\n"
    "            <UserProg1Name></UserProg1Name>\n"
    "            <UserProg2Name></UserProg2Name>\n"
    "            <UserProg1Dos16Mode>0</UserProg1Dos16Mode>\n"
    "            <UserProg2Dos16Mode>0</UserProg2Dos16Mode>\n"
    "            <nStopA1X>0</nStopA1X>\n"
    "            <nStopA2X>0</nStopA2X>\n"
    "          </AfterMake>\n"
    "          <SelectedForBatchBuild>1</SelectedForBatchBuild>\n"
    "          <SVCSIdString></SVCSIdString>\n"
    "        </TargetCommonOption>\n"
    "        <CommonProperty>\n"
    "          <UseCPPCompiler>0</UseCPPCompiler>\n"
    "          <RVCTCodeConst>0</RVCTCodeConst>\n"
    "          <RVCTZI>0</RVCTZI>\n"
    "          <RVCTOtherData>0</RVCTOtherData>\n"
    "          <ModuleSelection>0</ModuleSelection>\n"
    "          <IncludeInBuild>1</IncludeInBuild>\n"
    "          <AlwaysBuild>0</AlwaysBuild>\n"
    "          <GenerateAssemblyFile>0</GenerateAssemblyFile>\n"
    "          <AssembleAssemblyFile>0</AssembleAssemblyFile>\n"
    "          <PublicsOnly>0</PublicsOnly>\n"
    "          <StopOnExitCode>3</StopOnExitCode>\n"
    "          <CustomArgument></CustomArgument>\n"
    "          <IncludeLibraryModules></IncludeLibraryModules>\n"
    "          <ComprImg>1</ComprImg>\n"
    "        </CommonProperty>\n"
    "        <DllOption>\n"
    "          <SimDllName></SimDllName>\n"
    "          <SimDllArguments></SimDllArguments>\n"
    "          <SimDlgDll></SimDlgDll>\n"
    "          <SimDlgDllArguments></SimDlgDllArguments>\n"
    "          <TargetDllName></TargetDllName>\n"
    "          <TargetDllArguments></TargetDllArguments>\n"
    "          <TargetDlgDll></TargetDlgDll>\n"
    "          <TargetDlgDllArguments></TargetDlgDllArguments>\n"
    "        </DllOption>\n"
    "        <DebugOption>\n"
    "          <OPTHX>\n"
    "            <HexSelection>1</HexSelection>\n"
    "            <HexRangeLowAddress>0</HexRangeLowAddress>\n"
    "            <HexRangeHighAddress>0</HexRangeHighAddress>\n"
    "            <HexOffset>0</HexOffset>\n"
    "            <Oh166RecLen>16</Oh166RecLen>\n"
    "          </OPTHX>\n"
    "        </DebugOption>\n"
    "        <Utilities>\n"
    "          <Flash1>\n"
    "            <UseTargetDll>1</UseTargetDll>\n"
    "            <UseExternalTool>0</UseExternalTool>\n"
    "            <RunIndependent>0</RunIndependent>\n"
    "            <UpdateFlashBeforeDebugging>1</UpdateFlashBeforeDebugging>\n"
    "            <Capability>1</Capability>\n"
    "            <DriverSelection>4096</DriverSelection>\n"
    "          </Flash1>\n"
    "          <bUseTDR>1</bUseTDR>\n"
    "          <Flash2></Flash2>\n"
    "          <Flash3></Flash3>\n"
    "          <Flash4></Flash4>\n"
    "          <pFcarmOut></pFcarmOut>\n"
    "          <pFcarmGrp></pFcarmGrp>\n"
    "          <pFcArmRoot></pFcArmRoot>\n"
    "          <FcArmLst>0</FcArmLst>\n"
    "        </Utilities>\n"
    "        <TargetArmAds>\n"
    "          <ArmAdsMisc>\n"
    "            <GenerateListings>0</GenerateListings>\n"
    "            <asHll>1</asHll>\n"
    "            <asAsm>1</asAsm>\n"
    "            <asMacX>1</asMacX>\n"
    "            <asSyms>1</asSyms>\n"
    "            <asFals>1</asFals>\n"
    "            <asDbgD>1</asDbgD>\n"
    "            <asForm>1</asForm>\n"
    "            <ldLst>0</ldLst>\n"
    "            <ldmm>1</ldmm>\n"
    "            <ldXref>1</ldXref>\n"
    "            <BigEnd>0</BigEnd>\n"
    "            <AdsALst>1</AdsALst>\n"
    "            <AdsACrf>1</AdsACrf>\n"
    "            <AdsANop>0</AdsANop>\n"
    "            <AdsANot>0</AdsANot>\n"
    "            <AdsLLst>1</AdsLLst>\n"
    "            <AdsLmap>1</AdsLmap>\n"
    "            <AdsLcgr>1</AdsLcgr>\n"
    "            <AdsLsym>1</AdsLsym>\n"
    "            <AdsLszi>1</AdsLszi>\n"
    "            <AdsLtoi>1</AdsLtoi>\n"
    "            <AdsLsun>1</AdsLsun>\n"
    "            <AdsLven>1</AdsLven>\n"
    "            <AdsLsxf>1</AdsLsxf>\n"
    "            <RvctClst>0</RvctClst>\n"
    "            <GenPPlst>0</GenPPlst>\n"
    "            <AdsCpuType></AdsCpuType>\n"
    "            <RvctDeviceName></RvctDeviceName>\n"
    "            <mOS>0</mOS>\n"
    "            <uocRom>0</uocRom>\n"
    "            <uocRam>0</uocRam>\n"
    "            <hadIROM>0</hadIROM>\n"
    "            <hadIRAM>0</hadIRAM>\n"
    "            <hadXRAM>0</hadXRAM>\n"
    "            <uocXRam>0</uocXRam>\n"
    "            <RvdsVP>0</RvdsVP>\n"
    "            <RvdsMve>0</RvdsMve>\n"
    "            <RvdsCdeCp>0</RvdsCdeCp>\n"
    "            <nBranchProt>0</nBranchProt>\n"
    "            <hadIRAM2>0</hadIRAM2>\n"
    "            <hadIROM2>0</hadIROM2>\n"
    "            <StupSel>8</StupSel>\n"
    "            <useUlib>0</useUlib>\n"
    "            <EndSel>1</EndSel>\n"
    "            <uLtcg>0</uLtcg>\n"
    "            <nSecure>0</nSecure>\n"
    "            <RoSelD>3</RoSelD>\n"
    "            <RwSelD>3</RwSelD>\n"
    "            <CodeSel>0</CodeSel>\n"
    "            <OptFeed>0</OptFeed>\n"
    "            <NoZi1>0</NoZi1>\n"
    "            <NoZi2>0</NoZi2>\n"
    "            <NoZi3>0</NoZi3>\n"
    "            <NoZi4>0</NoZi4>\n"
    "            <NoZi5>0</NoZi5>\n"
    "            <Ro1Chk>0</Ro1Chk>\n"
    "            <Ro2Chk>0</Ro2Chk>\n"
    "            <Ro3Chk>0</Ro3Chk>\n"
    "            <Ir1Chk>1</Ir1Chk>\n"
    "            <Ir2Chk>0</Ir2Chk>\n"
    "            <Ra1Chk>0</Ra1Chk>\n"
    "            <Ra2Chk>0</Ra2Chk>\n"
    "            <Ra3Chk>0</Ra3Chk>\n"
    "            <Im1Chk>1</Im1Chk>\n"
    "            <Im2Chk>0</Im2Chk>\n"
    "            <RvctStartVector></RvctStartVector>\n"
    "          </ArmAdsMisc>\n"
    "          <Cads>\n"
    "            <interw>1</interw>\n"
    "            <Optim>0</Optim>\n"
    "            <oTime>0</oTime>\n"
    "            <SplitLS>0</SplitLS>\n"
    "            <OneElfS>1</OneElfS>\n"
    "            <Strict>0</Strict>\n"
    "            <EnumInt>0</EnumInt>\n"
    "            <PlainCh>0</PlainCh>\n"
    "            <Ropi>0</Ropi>\n"
    "            <Rwpi>0</Rwpi>\n"
    "            <wLevel>0</wLevel>\n"
    "            <uThumb>0</uThumb>\n"
    "            <uSurpInc>0</uSurpInc>\n"
    "            <uC99>0</uC99>\n"
    "            <uGnu>0</uGnu>\n"
    "            <useXO>0</useXO>\n"
    "            <v6Lang>0</v6Lang>\n"
    "            <v6LangP>0</v6LangP>\n"
    "            <vShortEn>1</vShortEn>\n"
    "            <vShortWch>1</vShortWch>\n"
    "            <v6Lto>0</v6Lto>\n"
    "            <v6WtE>0</v6WtE>\n"
    "            <v6Rtti>0</v6Rtti>\n"
    "            <VariousControls>\n"
    "              <MiscControls></MiscControls>\n"
    "              <Define></Define>\n"
    "              <Undefine></Undefine>\n"
    "              <IncludePath></IncludePath>\n"
    "            </VariousControls>\n"
    "          </Cads>\n"
    "          <Aads>\n"
    "            <interw>1</interw>\n"
    "            <Ropi>0</Ropi>\n"
    "            <Rwpi>0</Rwpi>\n"
    "            <thumb>0</thumb>\n"
    "            <SplitLS>0</SplitLS>\n"
    "            <SwStkChk>0</SwStkChk>\n"
    "            <NoWarn>0</NoWarn>\n"
    "            <uSurpInc>0</uSurpInc>\n"
    "            <useXO>0</useXO>\n"
    "            <ClangAsOpt>1</ClangAsOpt>\n"
    "            <VariousControls>\n"
    "              <MiscControls></MiscControls>\n"
    "              <Define></Define>\n"
    "              <Undefine></Undefine>\n"
    "              <IncludePath></IncludePath>\n"
    "            </VariousControls>\n"
    "          </Aads>\n"
    "          <LDads>\n"
    "            <umfTarg>1</umfTarg>\n"
    "            <Ropi>0</Ropi>\n"
    "            <Rwpi>0</Rwpi>\n"
    "            <noStLib>0</noStLib>\n"
    "            <RepFail>1</RepFail>\n"
    "            <useFile>0</useFile>\n"
    "            <TextAddressRange></TextAddressRange>\n"
    "            <DataAddressRange></DataAddressRange>\n"
    "            <pXoBase></pXoBase>\n"
    "            <ScatterFile></ScatterFile>\n"
    "            <IncludeLibs></IncludeLibs>\n"
    "            <IncludeLibsPath></IncludeLibsPath>\n"
    "            <Misc></Misc>\n"
    "            <LinkerInputFile></LinkerInputFile>\n"
    "            <DisabledWarnings></DisabledWarnings>\n"
    "          </LDads>\n"
    "        </TargetArmAds>\n"
    "      </TargetOption>\n"
    "      <Groups>\n"
    "      </Groups>\n"
    "    </Target>\n"
    "  </Targets>\n"
    "\n"
    "</Project>\n";

void keil_result_free(keil_result *r) {
    free(r->file);
    sv_free(&r->targets); sv_free(&r->added); sv_free(&r->notes);
    memset(r, 0, sizeof *r);
}

/* a <Target> block: [start of its line, end of its </Target> line) */
typedef struct { size_t a, b; char *name; } block;

static int find_blocks(const char *s, block **out) {
    int n = 0;
    *out = NULL;
    for (const char *p = s; (p = strstr(p, "<Target>"));) {
        const char *e = strstr(p, "</Target>");
        if (!e) break;
        e += strlen("</Target>");
        if (*e == '\r') e++;
        if (*e == '\n') e++;
        *out = xrealloc(*out, (size_t)(n + 1) * sizeof **out);
        size_t a = line_start(s, (size_t)(p - s));
        char *body = xmalloc((size_t)(e - s) - a + 1);
        memcpy(body, s + a, (size_t)(e - s) - a);
        body[(size_t)(e - s) - a] = 0;
        (*out)[n++] = (block){ a, (size_t)(e - s), get_tag(body, "TargetName") };
        free(body);
        p = e;
    }
    return n;
}

int keil_export(const char *proj_file, const char *config, const char *out, keil_result *r, char *err, size_t nerr) {
    memset(r, 0, sizeof *r);
    project p;
    if (proj_load(proj_file, &p, err, nerr)) return -1;
    if (p.cargo) { snprintf(err, nerr, "%s is built by cargo: µVision builds C and C++", p.name); proj_free(&p); return -1; }
    char cwd[4096];
    if (out && out[0] != '/' && getcwd(cwd, sizeof cwd)) { char *a = xprintf("%s/%s", cwd, out); r->file = norm(a); free(a); }
    else r->file = out ? norm(out) : xprintf("%s/%s.uvprojx", p.root, p.name);
    char *outdir = xstrdup(r->file);
    *strrchr(outdir, '/') = 0;
    if (!*outdir) { free(outdir); outdir = xstrdup("/"); }

    /* hxide's targets, as µVision's fields */
    int nt = p.targets.n ? p.targets.n : 1;
    ktarget *kt = calloc((size_t)nt, sizeof *kt);
    int rc = 0;
    strv host_libs = { 0 };
    for (int i = 0; i < nt && !rc; i++)
        rc = load_target(p.file, p.targets.n ? p.targets.v[i] : NULL, config, outdir, &kt[i], r, &host_libs, err, nerr);
    if (host_libs.n) {
        buf b = { 0 };
        for (int i = 0; i < host_libs.n; i++) buf_addf(&b, "%s%s", i ? " " : "", host_libs.v[i]);
        note(r, xprintf("libs = %s aren't exported: µVision links its own C library (a .a or .lib file in libs is linked in)", b.s));
        buf_free(&b);
    }
    sv_free(&host_libs);

    /* the file as it is, or a new one with a target to copy */
    char *text = NULL;
    if (!rc) {
        text = read_file(r->file, NULL);
        if (text && (!strstr(text, "<Project") || !strstr(text, "</Targets>") || !strstr(text, "<Target>"))) {
            snprintf(err, nerr, "%s isn't a µVision project (no <Targets> in it)", r->file);
            rc = -1;
        } else if (!text) {
            r->created = 1;
            text = xstrdup(TEMPLATE);
            char *o = xprintf(".\\Objects\\%s\\", kt[0].name), *l = xprintf(".\\Listings\\%s\\", kt[0].name), *n = esc(kt[0].name);
            set_tag(&text, NULL, "TargetName", n);
            set_tag(&text, NULL, "OutputDirectory", o);
            set_tag(&text, NULL, "ListingPath", l);
            free(o); free(l); free(n);
        }
    }
    int crlf = text && strstr(text, "\r\n");
    if (crlf) {                                            /* µVision on Windows: work in \n, write \r\n back */
        char *w = text;
        for (char *c = text; *c; c++) if (*c != '\r') *w++ = *c;
        *w = 0;
    }

    if (!rc) {
        block *bl;
        int nb = find_blocks(text, &bl);
        int tpl = 0, tpl_dev = 0;                          /* new targets copy the first with a device */
        int *nodev = calloc((size_t)nb + 1, sizeof *nodev);
        for (int i = nb - 1; i >= 0; i--) {
            char *blk = xmalloc(bl[i].b - bl[i].a + 1);
            memcpy(blk, text + bl[i].a, bl[i].b - bl[i].a); blk[bl[i].b - bl[i].a] = 0;
            char *dev = get_tag(blk, "Device");
            if (*dev) tpl = i, tpl_dev = 1;
            else nodev[i] = 1;
            free(dev); free(blk);
        }
        char *tpl_text = NULL, *tpl_name = NULL;
        if (nb) {
            tpl_text = xmalloc(bl[tpl].b - bl[tpl].a + 1);
            memcpy(tpl_text, text + bl[tpl].a, bl[tpl].b - bl[tpl].a); tpl_text[bl[tpl].b - bl[tpl].a] = 0;
            tpl_name = xstrdup(bl[tpl].name);
        }

        /* the blocks, back to front so the offsets stay good; then the new ones at the end */
        for (int i = nb - 1; i >= 0; i--) {
            int k = -1;
            for (int j = 0; j < nt; j++) { char *e = esc(kt[j].name); if (!strcmp(e, bl[i].name)) k = j; free(e); }
            if (k < 0) { note(r, xprintf("kept µVision's target '%s', which the project doesn't have", bl[i].name)); continue; }
            char *blk;
            if (nodev[i] && tpl_dev) {                     /* no device picked yet: the first one's, with its settings */
                blk = clone_as(tpl_text, kt[k].name);
                note(r, xprintf("%s had no device: it takes %s's, and its settings", kt[k].name, tpl_name));
            } else {
                blk = xmalloc(bl[i].b - bl[i].a + 1);
                memcpy(blk, text + bl[i].a, bl[i].b - bl[i].a); blk[bl[i].b - bl[i].a] = 0;
            }
            apply(&blk, &kt[k]);
            splice(&text, bl[i].a, bl[i].b, blk);
            free(blk);
            if (nodev[i] && tpl_dev) rte_share(&text, tpl_name, kt[k].name);
        }
        for (int j = 0; j < nt; j++) {
            int have = 0;
            for (int i = 0; i < nb; i++) { char *e = esc(kt[j].name); have |= !strcmp(e, bl[i].name); free(e); }
            if (!have) {
                char *blk = clone_as(tpl_text, kt[j].name);
                apply(&blk, &kt[j]);
                const char *end = strstr(text, "</Targets>");
                size_t at = line_start(text, (size_t)(end - text));
                splice(&text, at, at, blk);
                free(blk);
                rte_share(&text, tpl_name, kt[j].name);
                sv_push(&r->added, kt[j].name);
            }
            sv_push(&r->targets, kt[j].name);
        }
        for (int i = 0; i < nb; i++) free(bl[i].name);
        free(bl);
        free(nodev);
        free(tpl_text); free(tpl_name);
        if (r->created) sv_free(&r->added);

        buf w = { 0 };
        if (crlf) { for (char *c = text; *c; c++) buf_adds(&w, *c == '\n' ? "\r\n" : (char[]){ *c, 0 }); }
        else buf_adds(&w, text);
        if (write_file(r->file, w.s, w.n)) { snprintf(err, nerr, "can't write %s", r->file); rc = -1; }
        buf_free(&w);
    }

    for (int i = 0; i < nt; i++) ktarget_free(&kt[i]);
    free(kt);
    free(text);
    free(outdir);
    proj_free(&p);
    if (rc) keil_result_free(r);
    return rc;
}
