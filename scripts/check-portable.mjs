// Does a packaged player run on a clean machine?
//
// Reads every executable, shared library and Node addon under a release
// directory (the unpacked archive, or build/ with wasmcart-run and wgpu/) and
// fails when one of them needs something a clean install of the OS does not
// have and the archive does not ship:
//
//   linux   ELF: a DT_NEEDED library outside the baseline below that is not
//           shipped beside the file, or a symbol version newer than the
//           baseline (GLIBC above 2.34; for the libstdc++ users, GLIBCXX above
//           3.4.30, CXXABI above 1.3.13). wasmcart-run itself must not need
//           libstdc++ or libgcc_s at all: it links them statically.
//   macos   Mach-O: a dylib outside /usr/lib and /System/Library that is not an
//           @executable_path, @loader_path or @rpath name of a file in the
//           archive, or an LC_RPATH to an absolute directory outside the system
//           (a Homebrew prefix is not on a clean Mac).
//   windows PE: an imported or delay-loaded DLL that is neither a Windows
//           system DLL (or API set) nor shipped beside the exe or the importing
//           file. dawn.node's delay-loaded node.exe is the host exe itself.
//
// The libstdc++ cap is native-dawn's floor (its dawn.node and Dawn library are
// built with GCC 12), not this player's: wasmcart-run needs no libstdc++.
//
// Run: node scripts/check-portable.mjs <linux|macos|windows> <dir>
// Exit 0 when everything passes, 1 with one line per problem otherwise.
import fs from 'node:fs'
import path from 'node:path'

const [platform, root] = process.argv.slice(2)
if (!['linux', 'macos', 'windows'].includes(platform) || !root) {
  console.error('usage: node scripts/check-portable.mjs <linux|macos|windows> <dir>')
  process.exit(2)
}

const LINUX_LIBS = new Set([
  'libc.so.6', 'libm.so.6', 'libdl.so.2', 'libpthread.so.0', 'librt.so.1',
  'ld-linux-x86-64.so.2', 'ld-linux-aarch64.so.1',
  // system GL (Mesa or a vendor driver through glvnd): the player's one
  // runtime dependency
  'libEGL.so.1', 'libGLESv2.so.2',
])
// only for files that are not wasmcart-run (native-dawn's dawn.node and Dawn)
const LINUX_CXX_LIBS = new Set(['libstdc++.so.6', 'libgcc_s.so.1'])
const LINUX_MAX = { GLIBC: [2, 34], GLIBCXX: [3, 4, 30], CXXABI: [1, 3, 13], GCC: [7, 0, 0] }

const WINDOWS_DLLS = new Set([
  'kernel32', 'user32', 'gdi32', 'advapi32', 'shell32', 'ole32', 'oleaut32',
  'imm32', 'setupapi', 'version', 'winmm', 'ws2_32', 'crypt32', 'iphlpapi',
  'userenv', 'dbghelp', 'dxgi', 'd3d11', 'd3d12', 'd3dcompiler_47', 'bcrypt',
  'ntdll', 'psapi', 'shlwapi', 'comdlg32', 'dwmapi', 'uxtheme', 'hid',
  'xinput1_4', 'secur32', 'ncrypt', 'opengl32', 'dinput8', 'cfgmgr32',
  'powrprof', 'winhttp', 'wintrust', 'mswsock', 'normaliz', 'msvcrt',
  'comctl32', 'dsound', 'mfplat', 'mf', 'mfreadwrite', 'avrt', 'mmdevapi',
  'hidparse', 'wtsapi32', 'propsys', 'rpcrt4', 'sechost', 'shcore',
].map(n => n + '.dll'))

const problems = []
const fail = (file, msg) => problems.push(`${path.relative(root, file) || file}: ${msg}`)

function walk(dir) {
  const out = []
  for (const e of fs.readdirSync(dir, { withFileTypes: true })) {
    const p = path.join(dir, e.name)
    if (e.isDirectory()) out.push(...walk(p))
    else if (e.isFile()) out.push(p)
  }
  return out
}

const cmpVersion = (a, b) => {
  for (let i = 0; i < Math.max(a.length, b.length); i++) {
    const d = (a[i] || 0) - (b[i] || 0)
    if (d) return d
  }
  return 0
}

// ── ELF (64-bit little-endian) ─────────────────────────────────────────
function readElf(b) {
  if (b[4] !== 2 || b[5] !== 1) throw new Error('not a 64-bit little-endian ELF')
  const shoff = Number(b.readBigUInt64LE(0x28))
  const shentsize = b.readUInt16LE(0x3a), shnum = b.readUInt16LE(0x3c)
  const sh = []
  for (let i = 0; i < shnum; i++) {
    const o = shoff + i * shentsize
    sh.push({ type: b.readUInt32LE(o + 4), offset: Number(b.readBigUInt64LE(o + 0x18)),
      size: Number(b.readBigUInt64LE(o + 0x20)), link: b.readUInt32LE(o + 0x28) })
  }
  const str = (sec, i) => b.toString('latin1', sec.offset + i, b.indexOf(0, sec.offset + i))
  const needed = [], versions = []
  const dyn = sh.find(s => s.type === 6) // SHT_DYNAMIC
  if (dyn) {
    const strtab = sh[dyn.link]
    for (let o = dyn.offset; o < dyn.offset + dyn.size; o += 16) {
      const tag = Number(b.readBigInt64LE(o))
      if (tag === 0) break
      if (tag === 1) needed.push(str(strtab, Number(b.readBigUInt64LE(o + 8)))) // DT_NEEDED
    }
  }
  const verneed = sh.find(s => s.type === 0x6ffffffe) // SHT_GNU_verneed
  if (verneed) {
    const strtab = sh[verneed.link]
    let o = verneed.offset
    for (;;) {
      const cnt = b.readUInt16LE(o + 2), file = str(strtab, b.readUInt32LE(o + 4))
      let a = o + b.readUInt32LE(o + 8)
      for (let i = 0; i < cnt; i++) {
        versions.push({ file, name: str(strtab, b.readUInt32LE(a + 8)) })
        a += b.readUInt32LE(a + 12)
      }
      const next = b.readUInt32LE(o + 12)
      if (!next) break
      o += next
    }
  }
  return { needed, versions }
}

function checkElf(file, b, shipped) {
  const { needed, versions } = readElf(b)
  const isPlayer = path.basename(file) === 'wasmcart-run'
  for (const lib of needed) {
    if (LINUX_LIBS.has(lib)) continue
    if (!isPlayer && LINUX_CXX_LIBS.has(lib)) continue
    if (shipped.has(path.join(path.dirname(file), lib))) continue
    fail(file, `needs ${lib}, which is not in the Linux baseline and not shipped beside it`)
  }
  for (const { file: from, name } of versions) {
    const m = /^(GLIBCXX|CXXABI|GLIBC|GCC)_([0-9.]+)$/.exec(name)
    if (!m) continue
    const v = m[2].split('.').map(Number)
    if (cmpVersion(v, LINUX_MAX[m[1]]) > 0) {
      fail(file, `needs ${name} (from ${from}), newer than the baseline ${m[1]}_${LINUX_MAX[m[1]].join('.')}`)
    }
  }
}

// ── Mach-O (64-bit, thin or fat) ───────────────────────────────────────
function machoSlices(b) {
  const magic = b.readUInt32BE(0)
  if (magic === 0xcafebabe) {
    const n = b.readUInt32BE(4), out = []
    for (let i = 0; i < n; i++) {
      const o = 8 + i * 20
      out.push(b.subarray(b.readUInt32BE(o + 8), b.readUInt32BE(o + 8) + b.readUInt32BE(o + 12)))
    }
    return out
  }
  return [b]
}

function readMacho(b) {
  if (b.readUInt32LE(0) !== 0xfeedfacf) throw new Error('not a 64-bit Mach-O')
  const ncmds = b.readUInt32LE(16)
  const dylibs = [], rpaths = []
  let o = 32
  const cstr = at => b.toString('utf8', at, b.indexOf(0, at))
  for (let i = 0; i < ncmds; i++) {
    const cmd = b.readUInt32LE(o), size = b.readUInt32LE(o + 4)
    // LC_LOAD_DYLIB, LC_LOAD_WEAK_DYLIB, LC_REEXPORT_DYLIB, LC_LAZY_LOAD_DYLIB, LC_LOAD_UPWARD_DYLIB
    if ([0xc, 0x80000018, 0x8000001f, 0x20, 0x80000023].includes(cmd)) dylibs.push(cstr(o + b.readUInt32LE(o + 8)))
    if (cmd === 0x8000001c) rpaths.push(cstr(o + b.readUInt32LE(o + 8))) // LC_RPATH
    o += size
  }
  return { dylibs, rpaths }
}

const isSystemDylib = p => p.startsWith('/usr/lib/') || p.startsWith('/System/Library/')

function checkMacho(file, b, shipped, exeDir) {
  for (const slice of machoSlices(b)) {
    const { dylibs, rpaths } = readMacho(slice)
    const expand = p => p.replace(/^@executable_path/, exeDir).replace(/^@loader_path/, path.dirname(file))
    for (const r of rpaths) {
      if (!r.startsWith('@') && !isSystemDylib(r + '/')) fail(file, `LC_RPATH ${r} is outside the system and the archive`)
    }
    for (const d of dylibs) {
      if (isSystemDylib(d)) continue
      let ok = false
      if (d.startsWith('@rpath/')) {
        ok = rpaths.some(r => r.startsWith('@') && shipped.has(path.normalize(path.join(expand(r), d.slice(7)))))
      } else if (d.startsWith('@executable_path/') || d.startsWith('@loader_path/')) {
        ok = shipped.has(path.normalize(expand(d)))
      }
      if (!ok) fail(file, `loads ${d}, which is neither a system library nor shipped in the archive`)
    }
  }
}

// ── PE32+ ───────────────────────────────────────────────────────────────
function readPe(b) {
  const pe = b.readUInt32LE(0x3c)
  if (b.readUInt32LE(pe) !== 0x4550) throw new Error('not a PE file')
  const optional = pe + 24
  if (b.readUInt16LE(optional) !== 0x20b) throw new Error('not PE32+')
  const dir = i => ({ rva: b.readUInt32LE(optional + 112 + i * 8), size: b.readUInt32LE(optional + 116 + i * 8) })
  const sectionTable = optional + b.readUInt16LE(pe + 20)
  const sections = []
  for (let i = 0; i < b.readUInt16LE(pe + 6); i++) {
    const s = sectionTable + i * 40
    sections.push({ va: b.readUInt32LE(s + 12), size: Math.max(b.readUInt32LE(s + 8), b.readUInt32LE(s + 16)), raw: b.readUInt32LE(s + 20) })
  }
  const off = rva => {
    const s = sections.find(s => rva >= s.va && rva < s.va + s.size)
    if (!s) throw new Error(`RVA 0x${rva.toString(16)} is in no section`)
    return rva - s.va + s.raw
  }
  const str = rva => { const o = off(rva); return b.toString('latin1', o, b.indexOf(0, o)) }
  const imports = [], delayed = []
  const imp = dir(1)
  if (imp.rva) for (let o = off(imp.rva); b.readUInt32LE(o + 12); o += 20) imports.push(str(b.readUInt32LE(o + 12)))
  const del = dir(13)
  if (del.rva) for (let o = off(del.rva); b.readUInt32LE(o + 4); o += 32) delayed.push(str(b.readUInt32LE(o + 4)))
  return { imports, delayed }
}

function checkPe(file, b, shippedLower, exeDir) {
  const { imports, delayed } = readPe(b)
  const ok = dll => {
    const n = dll.toLowerCase()
    if (WINDOWS_DLLS.has(n) || /^(api|ext)-ms-win-/.test(n)) return true
    return shippedLower.has(path.join(exeDir, n).toLowerCase()) ||
      shippedLower.has(path.join(path.dirname(file), n).toLowerCase())
  }
  for (const d of imports) if (!ok(d)) fail(file, `imports ${d}, which is neither a Windows system DLL nor shipped beside the exe or this file`)
  for (const d of delayed) {
    if (d.toLowerCase() === 'node.exe') continue // the host exe (native-dawn's delay-load hook)
    if (!ok(d)) fail(file, `delay-loads ${d}, which is neither a Windows system DLL nor shipped beside the exe or this file`)
  }
}

// ── walk the archive ────────────────────────────────────────────────────
const files = walk(path.resolve(root))
const shipped = new Set(files.map(f => path.normalize(f)))
const shippedLower = new Set(files.map(f => path.normalize(f).toLowerCase()))
const exeName = platform === 'windows' ? 'wasmcart-run.exe' : 'wasmcart-run'
const exe = files.find(f => path.basename(f) === exeName)
if (!exe) {
  console.error(`check-portable: no ${exeName} under ${root}`)
  process.exit(1)
}
const exeDir = path.dirname(exe)
let checked = 0
for (const f of files) {
  const fd = fs.openSync(f, 'r')
  const head = Buffer.alloc(4)
  fs.readSync(fd, head, 0, 4, 0)
  fs.closeSync(fd)
  const isElf = head.readUInt32BE(0) === 0x7f454c46
  const isMacho = head.readUInt32LE(0) === 0xfeedfacf || head.readUInt32BE(0) === 0xcafebabe
  const isPe = head.readUInt16LE(0) === 0x5a4d
  if (!isElf && !isMacho && !isPe) continue
  const kind = isElf ? 'linux' : isMacho ? 'macos' : 'windows'
  if (kind !== platform) { fail(f, `is a ${kind} binary in a ${platform} archive`); continue }
  const b = fs.readFileSync(f)
  try {
    if (isElf) checkElf(f, b, shipped)
    else if (isMacho) checkMacho(f, b, shipped, exeDir)
    else checkPe(f, b, shippedLower, exeDir)
  } catch (e) {
    fail(f, `could not be read: ${e.message}`)
  }
  checked++
}

for (const p of problems) console.log(`FAIL ${p}`)
console.log(`check-portable (${platform}): ${checked} binaries, ${problems.length} problem(s)`)
process.exit(problems.length ? 1 : 0)
