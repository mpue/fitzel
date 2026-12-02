// Fitzel.dll in the browser: the sources of sandbox/dotnet/Fitzel compiled for
// .NET's WebAssembly runtime (BROWSER), plus this file.
//
// There the engine does not host .NET. It is another WebAssembly module on the
// same page, with its own memory, and the two meet in JavaScript
// (web/fitzel-dotnet.js, linked into the web player). The engine calls the
// [JSExport]s below where the desktop engine calls ManagedApi. NativeApi's
// fields point at the methods below, each of which hands its arguments to its
// [JSImport]: the pointers as plain numbers into this runtime's memory, which
// the JavaScript side copies into the engine's memory and back.
using System;
using System.Runtime.InteropServices;
using System.Runtime.InteropServices.JavaScript;
using System.Runtime.Versioning;
using System.Text;

namespace Fitzel.Internal
{
    [SupportedOSPlatform("browser")]
    public static unsafe partial class Browser
    {
        // The WebAssembly SDK builds a program. The page starts the runtime and
        // takes the exports below; nothing ever runs Main.
        public static void Main() { }

        // --- The engine's way in (ManagedApi on the desktop) ------------------
        [JSExport]
        internal static int Init(int engineVersion)
        {
            if (engineVersion != Bridge.Version) return Bridge.Version;
            if (Bridge.N != null) return Bridge.Version;
            var n = (NativeApi*)NativeMemory.AllocZeroed((nuint)sizeof(NativeApi));
            n->Version = Bridge.Version;
            n->Log = &Log;
            n->Error = &Error;
            n->Input = &Input;
            n->MousePos = &MousePos;
            n->MouseWheel = &MouseWheel;
            n->ShowCursor = &ShowCursor;
            n->MouseRay = &MouseRay;
            n->Find = &Find;
            n->FindAll = &FindAll;
            n->GetVec = &GetVec;
            n->SetVec = &SetVec;
            n->Impulse = &Impulse;
            n->Info = &Info;
            n->SetActive = &SetActive;
            n->SetName = &SetName;
            n->SetParent = &SetParent;
            n->Destroy = &Destroy;
            n->Spawn = &Spawn;
            n->SpawnPrefab = &SpawnPrefab;
            n->Clone = &Clone;
            n->CastRay = &CastRay;
            n->Camera = &Camera;
            n->SetCamera = &SetCamera;
            n->Sound = &Sound;
            n->Hud = &Hud;
            n->TerrainHeight = &TerrainHeight;
            n->GetFloat = &GetFloat;
            n->SetFloat = &SetFloat;
            n->SetHudText = &SetHudText;
            n->Scene = &Scene;
            n->Anim = &Anim;
            n->CallApi = &CallApi;
            Bridge.N = n;
            return Bridge.Version;
        }

        [JSExport]
        internal static int Load(byte[] dll, byte[] pdb)
        {
            fixed (byte* d = dll)
            fixed (byte* p = pdb)
                return Bridge.Load(d, dll?.Length ?? 0, p, pdb?.Length ?? 0);
        }

        [JSExport]
        internal static void Unload() => Bridge.Unload();

        [JSExport]
        internal static int Create(int entity, string cls)
        {
            fixed (byte* p = Utf8.Of(cls)) return Bridge.Create(entity, p);
        }

        [JSExport]
        internal static void SetParam(int h, string name, int type, double num, int b, string str,
                                      double x, double y, double z)
        {
            float* v = stackalloc float[3];
            v[0] = (float)x;
            v[1] = (float)y;
            v[2] = (float)z;
            fixed (byte* np = Utf8.Of(name))
            fixed (byte* sp = Utf8.Of(str))
                Bridge.SetParam(h, np, type, num, b, sp, v);
        }

        [JSExport]
        internal static int Call(int h, int fn, float dt, float time) => Bridge.Call(h, fn, dt, time);

        [JSExport]
        internal static void DestroyScript(int h) => Bridge.Destroy(h);

        // --- The engine (NativeApi) -------------------------------------------
        const string M = "fitzel";

        [JSImport("log", M)] private static partial void JsLog(nint s);
        [JSImport("error", M)] private static partial void JsError(nint s);
        [JSImport("input", M)] private static partial int JsInput(int what, int code);
        [JSImport("mousePos", M)] private static partial int JsMousePos(nint xy);
        [JSImport("mouseWheel", M)] private static partial float JsMouseWheel();
        [JSImport("showCursor", M)] private static partial void JsShowCursor(int on);
        [JSImport("mouseRay", M)] private static partial int JsMouseRay(nint o, nint d);
        [JSImport("find", M)] private static partial int JsFind(nint name);
        [JSImport("findAll", M)] private static partial int JsFindAll(nint name, nint outIds, int cap);
        [JSImport("getVec", M)] private static partial int JsGetVec(int id, int what, nint v);
        [JSImport("setVec", M)] private static partial void JsSetVec(int id, int what, nint v);
        [JSImport("impulse", M)] private static partial void JsImpulse(int id, nint imp, nint at);
        [JSImport("info", M)] private static partial int JsInfo(int id, nint tpa, nint name, int cap);
        [JSImport("setActive", M)] private static partial void JsSetActive(int id, int on);
        [JSImport("setName", M)] private static partial void JsSetName(int id, nint name);
        [JSImport("setParent", M)] private static partial void JsSetParent(int id, int parent);
        [JSImport("destroy", M)] private static partial void JsDestroy(int id);
        [JSImport("spawn", M)] private static partial int JsSpawn(nint block);
        [JSImport("spawnPrefab", M)] private static partial int JsSpawnPrefab(nint name, nint pos, float yaw);
        [JSImport("clone", M)] private static partial int JsClone(int id, nint name);
        [JSImport("castRay", M)] private static partial int JsCastRay(nint o, nint d, float maxDist, nint hit);
        [JSImport("camera", M)] private static partial void JsCamera(nint pos, nint dir, nint screen);
        [JSImport("setCamera", M)] private static partial void JsSetCamera(int what, nint v);
        [JSImport("sound", M)] private static partial void JsSound(nint name, float vol, float pitch, nint pos, float nearM, float farM);
        [JSImport("hud", M)] private static partial void JsHud(nint block, nint text);
        [JSImport("terrainHeight", M)] private static partial float JsTerrainHeight(float x, float z);
        [JSImport("getFloat", M)] private static partial float JsGetFloat(int what);
        [JSImport("setFloat", M)] private static partial void JsSetFloat(int what, float v);
        [JSImport("setHudText", M)] private static partial void JsSetHudText(nint text);
        [JSImport("scene", M)] private static partial void JsScene(int what, nint name);
        [JSImport("anim", M)] private static partial void JsAnim(int id, int what, nint name, float v);
        [JSImport("callApi", M)] private static partial string JsCallApi(nint table, nint fn, nint args, nint ok);

        static void Log(byte* s) => JsLog((nint)s);
        static void Error(byte* s) => JsError((nint)s);
        static int Input(int what, int code) => JsInput(what, code);
        static int MousePos(float* xy) => JsMousePos((nint)xy);
        static float MouseWheel() => JsMouseWheel();
        static void ShowCursor(int on) => JsShowCursor(on);
        static int MouseRay(float* o, float* d) => JsMouseRay((nint)o, (nint)d);
        static int Find(byte* name) => JsFind((nint)name);
        static int FindAll(byte* name, int* outIds, int cap) => JsFindAll((nint)name, (nint)outIds, cap);
        static int GetVec(int id, int what, float* v) => JsGetVec(id, what, (nint)v);
        static void SetVec(int id, int what, float* v) => JsSetVec(id, what, (nint)v);
        static void Impulse(int id, float* imp, float* at) => JsImpulse(id, (nint)imp, (nint)at);
        static int Info(int id, int* tpa, byte* name, int cap) => JsInfo(id, (nint)tpa, (nint)name, cap);
        static void SetActive(int id, int on) => JsSetActive(id, on);
        static void SetName(int id, byte* name) => JsSetName(id, (nint)name);
        static void SetParent(int id, int parent) => JsSetParent(id, parent);
        static void Destroy(int id) => JsDestroy(id);
        static int Spawn(SpawnBlock* b) => JsSpawn((nint)b);
        static int SpawnPrefab(byte* name, float* pos, float yaw) => JsSpawnPrefab((nint)name, (nint)pos, yaw);
        static int Clone(int id, byte* name) => JsClone(id, (nint)name);
        static int CastRay(float* o, float* d, float maxDist, HitBlock* hit) =>
            JsCastRay((nint)o, (nint)d, maxDist, (nint)hit);
        static void Camera(float* pos, float* dir, float* screen) => JsCamera((nint)pos, (nint)dir, (nint)screen);
        static void SetCamera(int what, float* v) => JsSetCamera(what, (nint)v);
        static void Sound(byte* name, float vol, float pitch, float* pos, float nearM, float farM) =>
            JsSound((nint)name, vol, pitch, (nint)pos, nearM, farM);
        static void Hud(HudBlock* b, byte* text) => JsHud((nint)b, (nint)text);
        static float TerrainHeight(float x, float z) => JsTerrainHeight(x, z);
        static float GetFloat(int what) => JsGetFloat(what);
        static void SetFloat(int what, float v) => JsSetFloat(what, v);
        static void SetHudText(byte* text) => JsSetHudText((nint)text);
        static void Scene(int what, byte* name) => JsScene(what, (nint)name);
        static void Anim(int id, int what, byte* name, float v) => JsAnim(id, what, (nint)name, v);

        // The answer comes back as a string (the engine's copy is in the engine's
        // memory) and is kept here as UTF-8 until the next call, as the engine
        // keeps its own -- LuaApi.cs copies it at once.
        static byte* answer;
        static int answerCap;

        static byte* CallApi(byte* table, byte* fn, byte* args, int* ok)
        {
            string s = JsCallApi((nint)table, (nint)fn, (nint)args, (nint)ok) ?? "";
            int n = Encoding.UTF8.GetByteCount(s) + 1;
            if (n > answerCap)
            {
                NativeMemory.Free(answer);
                answerCap = Math.Max(n, answerCap * 2);
                answer = (byte*)NativeMemory.Alloc((nuint)answerCap);
            }
            fixed (char* c = s) Encoding.UTF8.GetBytes(c, s.Length, answer, answerCap);
            answer[n - 1] = 0;
            return answer;
        }
    }
}
