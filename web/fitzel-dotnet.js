// C# in the browser, the engine's half: linked into the web player
// (--js-library, sandbox/CMakeLists.txt).
//
// A C# game's scripts run in .NET's own WebAssembly runtime, which the page
// starts beside the engine before main() (web/index.html) and leaves in
// globalThis.fitzelDotnet: { runtime, exports } -- the exports being
// Fitzel.Internal.Browser (sandbox/dotnet/Fitzel.Web/Browser.cs). Two modules,
// two memories, met here:
//
//   engine -> C#   CSharpHost.cpp calls fitzel_dotnet_* where the desktop calls
//                  ManagedApi; they call the runtime's [JSExport]s.
//   C# -> engine   NativeApi's fields in Fitzel.dll end in the runtime's
//                  "fitzel" imports, set below; each calls the engine's own
//                  function from its table (g_native in CSharpHost.cpp).
//
// The runtime passes its pointers as numbers into ITS memory. Whatever they
// point at is copied onto the engine's stack for the call and, where the
// engine writes, back again afterwards; the sizes are those of the C structs
// and buffers in CSharpHost.cpp and Interop.cs.
addToLibrary({
  $FitzelDotnet: { x: null },

  fitzel_dotnet_start__deps: ['$FitzelDotnet', '$wasmTable', '$stackSave',
                              '$stackRestore', '$stackAlloc', '$UTF8ToString'],
  fitzel_dotnet_start: (native, version) => {
    const dn = globalThis.fitzelDotnet;
    if (!dn || !dn.runtime || !dn.exports) return 0;
    const rt = dn.runtime;
    native >>>= 0;

    // CsNativeApi's function fields, in order, after its int version.
    const names = ['log', 'error', 'input', 'mousePos', 'mouseWheel', 'showCursor', 'mouseRay',
                   'find', 'findAll', 'getVec', 'setVec', 'impulse', 'info', 'setActive', 'setName',
                   'setParent', 'destroy', 'spawn', 'spawnPrefab', 'clone', 'castRay', 'camera',
                   'setCamera', 'sound', 'hud', 'terrainHeight', 'getFloat', 'setFloat',
                   'setHudText', 'scene', 'anim', 'callApi'];
    const f = {};
    names.forEach((n, i) => { f[n] = wasmTable.get(HEAPU32[(native >> 2) + 1 + i]); });

    // The runtime's memory, as it is now (it grows).
    const u8 = () => rt.localHeapViewU8();
    // A NUL-terminated string of the runtime's onto the engine's stack.
    const str = (p) => {
      if (!p) return 0;
      const h = u8();
      const end = h.indexOf(0, p);
      const q = stackAlloc(end - p + 1);
      HEAPU8.set(h.subarray(p, end + 1), q);
      return q;
    };
    // n bytes of the runtime's at p onto the engine's stack; 0 stays 0.
    const take = (p, n) => {
      if (!p) return 0;
      const q = stackAlloc(n);
      HEAPU8.set(u8().subarray(p, p + n), q);
      return q;
    };
    // ... and what the engine left there, back.
    const give = (q, p, n) => { if (p && n > 0) u8().set(HEAPU8.subarray(q, q + n), p); };
    // Every call that puts anything on the stack takes it off again.
    const scoped = (body) => function () {
      const sp = stackSave();
      try { return body.apply(null, arguments); } finally { stackRestore(sp); }
    };

    rt.setModuleImports('fitzel', {
      log: scoped((s) => f.log(str(s))),
      error: scoped((s) => f.error(str(s))),
      input: (what, code) => f.input(what, code),
      mousePos: scoped((p) => { const q = take(p, 8); const r = f.mousePos(q); give(q, p, 8); return r; }),
      mouseWheel: () => f.mouseWheel(),
      showCursor: (on) => f.showCursor(on),
      mouseRay: scoped((o, d) => {
        const qo = take(o, 12), qd = take(d, 12);
        const r = f.mouseRay(qo, qd);
        give(qo, o, 12); give(qd, d, 12);
        return r;
      }),
      find: scoped((s) => f.find(str(s))),
      findAll: scoped((s, out, cap) => {
        const qs = str(s), q = stackAlloc(4 * cap);
        const n = f.findAll(qs, q, cap);
        give(q, out, 4 * Math.min(n, cap));
        return n;
      }),
      getVec: scoped((id, what, p) => { const q = take(p, 12); const r = f.getVec(id, what, q); give(q, p, 12); return r; }),
      setVec: scoped((id, what, p) => f.setVec(id, what, take(p, 12))),
      impulse: scoped((id, imp, at) => f.impulse(id, take(imp, 12), take(at, 12))),
      info: scoped((id, tpa, name, cap) => {
        const qt = take(tpa, 12), qn = take(name, cap);
        const r = f.info(id, qt, qn, cap);
        give(qt, tpa, 12); give(qn, name, cap);
        return r;
      }),
      setActive: (id, on) => f.setActive(id, on),
      setName: scoped((id, s) => f.setName(id, str(s))),
      setParent: (id, parent) => f.setParent(id, parent),
      destroy: (id) => f.destroy(id),
      // CsSpawn: 20 numbers, then the four strings name, model, material, script.
      spawn: scoped((b) => {
        const q = take(b, 96);
        const ptrs = rt.localHeapViewU32();
        for (let k = 0; k < 4; k++) HEAPU32[(q >> 2) + 20 + k] = str(ptrs[(b >> 2) + 20 + k]);
        return f.spawn(q);
      }),
      spawnPrefab: scoped((s, pos, yaw) => f.spawnPrefab(str(s), take(pos, 12), yaw)),
      clone: scoped((id, s) => f.clone(id, str(s))),
      // CsHit: position, normal, id, distance -- 32 bytes.
      castRay: scoped((o, d, maxDist, hit) => {
        const qh = take(hit, 32);
        const r = f.castRay(take(o, 12), take(d, 12), maxDist, qh);
        give(qh, hit, 32);
        return r;
      }),
      camera: scoped((pos, dir, screen) => {
        const a = take(pos, 12), b = take(dir, 12), c = take(screen, 8);
        f.camera(a, b, c);
        give(a, pos, 12); give(b, dir, 12); give(c, screen, 8);
      }),
      setCamera: scoped((what, v) => f.setCamera(what, take(v, 12))),
      sound: scoped((s, vol, pitch, pos, nearM, farM) => f.sound(str(s), vol, pitch, take(pos, 12), nearM, farM)),
      // CsHud: kind, a[6], size, align, bold, col, col2 -- 48 bytes.
      hud: scoped((b, text) => f.hud(take(b, 48), str(text))),
      terrainHeight: (x, z) => f.terrainHeight(x, z),
      getFloat: (what) => f.getFloat(what),
      setFloat: (what, v) => f.setFloat(what, v),
      setHudText: scoped((s) => f.setHudText(str(s))),
      scene: scoped((what, s) => f.scene(what, str(s))),
      anim: scoped((id, what, s, v) => f.anim(id, what, str(s), v)),
      // The answer is the engine's (valid until its next call): a JS string now.
      callApi: scoped((t, fn, a, ok) => {
        const qok = take(ok, 4);
        const r = f.callApi(str(t), str(fn), str(a), qok);
        give(qok, ok, 4);
        return UTF8ToString(r);
      }),
    });

    const v = dn.exports.Init(version);
    if (v === version) FitzelDotnet.x = dn.exports;
    return v;
  },

  fitzel_dotnet_load__deps: ['$FitzelDotnet'],
  fitzel_dotnet_load: (dll, dllLen, pdb, pdbLen) => {
    dll >>>= 0; pdb >>>= 0;
    // slice(): a copy out of the shared engine memory, which the runtime's
    // marshaller copies once more into its own.
    return FitzelDotnet.x.Load(HEAPU8.slice(dll, dll + dllLen),
                               pdb && pdbLen > 0 ? HEAPU8.slice(pdb, pdb + pdbLen) : null);
  },

  fitzel_dotnet_unload__deps: ['$FitzelDotnet'],
  fitzel_dotnet_unload: () => { FitzelDotnet.x.Unload(); },

  fitzel_dotnet_create__deps: ['$FitzelDotnet', '$UTF8ToString'],
  fitzel_dotnet_create: (entity, cls) => FitzelDotnet.x.Create(entity, UTF8ToString(cls >>> 0)),

  fitzel_dotnet_set_param__deps: ['$FitzelDotnet', '$UTF8ToString'],
  fitzel_dotnet_set_param: (h, name, type, num, b, str, vec) => {
    vec >>>= 0;
    const v = vec ? [HEAPF32[vec >> 2], HEAPF32[(vec >> 2) + 1], HEAPF32[(vec >> 2) + 2]] : [0, 0, 0];
    FitzelDotnet.x.SetParam(h, UTF8ToString(name >>> 0), type, num, b, UTF8ToString(str >>> 0), v[0], v[1], v[2]);
  },

  fitzel_dotnet_call__deps: ['$FitzelDotnet'],
  fitzel_dotnet_call: (h, fn, dt, time) => FitzelDotnet.x.Call(h, fn, dt, time),

  fitzel_dotnet_destroy__deps: ['$FitzelDotnet'],
  fitzel_dotnet_destroy: (h) => { FitzelDotnet.x.DestroyScript(h); },
});
