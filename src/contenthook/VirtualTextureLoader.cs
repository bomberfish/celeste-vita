// Replacement for Monocle.VirtualTexture::Reload.
//
// Why this exists: Monocle's own Reload decodes Celeste's .data format into a
// static 64 MiB buffer and creates a SurfaceFormat.Color texture per atlas --
// 1010 MiB across the 1065 atlases, against roughly 340 MiB of usable RAM. The
// packaged .cvtx form is 207 MiB because it is block-compressed, but Monocle
// cannot read it. So this method replaces Reload entirely and prefers .cvtx,
// falling back to the game's own format when it is not there.
//
// Everything is reached by reflection: the port is built without Celeste.exe or
// FNA.dll (they belong to the player), so it cannot reference either at compile
// time. Types are resolved once and cached.
//
// The original method is never called -- the detour that installs this does not
// return to it -- so all four of Reload's branches are reproduced here:
// solid-colour, .data, .png, and unknown-extension.

using System;
using System.Threading;
using System.Diagnostics;
using System.IO;
using System.Reflection;
using System.Runtime.InteropServices;

namespace CelesteVita
{
    public static class VirtualTextureLoader
    {
        static bool initialised;
        static bool usable;

        static PropertyInfo pPath, pWidth, pHeight;
        static FieldInfo fTexture, fColor;
        static Type tTexture2D, tGraphicsDevice, tSurfaceFormat, tColor;
        static MethodInfo mFromStream, mSetDataByte, mSetDataColor, mSetDataPointer;
        static object graphicsDevice;

        /// Entry point called by the native detour, with the VirtualTexture as
        /// its only argument. Never throws: a failure here would surface as a
        /// crash inside a JIT trampoline with no usable stack.
        // Must match VITA_THREAD_MARK_* in src/monovita/vita_thread.h.
        const int MarkNone = 0;
        const int MarkTextureDecode = 1;

        [System.Runtime.InteropServices.DllImport("celestevita",
            EntryPoint = "vita_thread_mark")]
        static extern void vita_thread_mark(int code);

        static bool markUnavailable;
        static bool s_tracedFirst;

        /// Never throws and never retries after a failure: the marker is a
        /// diagnostic, and a port built without it must still load textures.
        static void Mark(int code)
        {
            if (markUnavailable)
            {
                return;
            }
            try
            {
                vita_thread_mark(code);
            }
            catch (Exception)
            {
                markUnavailable = true;
            }
        }

        public static void Reload(object asset)
        {
            // Step trace for the FIRST call only.
            //
            // The native stub logs "detour entered" before calling this and "managed
            // replacement returned" after (src/monovita/mono_boot.c). On hardware every
            // run shows the first and never the second, so the process dies in here --
            // and the catch below would have logged a managed exception, so it is a hard
            // native fault, not a throw. Five candidate steps, one line each, first call
            // only: zero cost after the first texture and it names the step.
            bool trace = !s_tracedFirst;
            s_tracedFirst = true;
            if (trace) Console.WriteLine("[cvtx] step: entered managed Reload");
            try
            {
                if (trace) Console.WriteLine("[cvtx] step: StateProbe.Start");
                StateProbe.Start();
                if (trace) Console.WriteLine("[cvtx] step: DeathTest.Start");
                DeathTest.Start();
                // The game assembly is whatever declared this VirtualTexture.
                PortraitProbe.Tick(asset.GetType().Assembly);
                // One-shot, and cheap after it has run: swaps the auto-save notice
                // over to Celeste's console wording once Dialog has loaded.
                ConsoleText.Tick(asset.GetType().Assembly);
                // Same tick source, same reasoning: this is the port's only
                // periodic managed callback. It is not per-frame, so the graphics
                // options appear a moment after the menu opens rather than with
                // it -- acceptable for a settings screen, and far cheaper than
                // detouring something that runs every frame.
                GraphicsMenu.Tick(asset.GetType().Assembly);
                // ButtonAssign is NOT called here any more.
                //
                // Doing so crashed every launch. The log ended exactly at "content
                // hook: detour entered" with no managed exception, which means the
                // process died inside this callback rather than throwing -- and the
                // only thing it newly did was re-enter Celeste.Input.Initialize()
                // from inside a content load. Input.Initialize deregisters and
                // rebuilds every VirtualButton the game holds; doing that while the
                // engine is mid-load, from a detour on the content path, is not
                // something Celeste is prepared for.
                //
                // It now runs from the safer point in GraphicsMenu's tick, which is
                // driven from SwapBuffers on the main thread between frames, and it
                // no longer re-initialises input at all -- see ButtonAssign.Apply.
                if (trace) Console.WriteLine("[cvtx] step: Initialise");
                if (!Initialise(asset))
                {
                    if (trace) Console.WriteLine("[cvtx] step: Initialise said no, returning");
                    return;
                }
                if (trace) Console.WriteLine("[cvtx] step: Mark (P/Invoke)");
                // Mark this thread while it is inside the port's own decoding.
                //
                // Celeste runs asset loading on a thread it calls FILE_LOADING,
                // and the port's cooperative-suspend race fails on exactly that
                // thread while it is running managed code rather than blocked in a
                // syscall. This method IS what that thread runs here, so whether
                // the marker is set when the race fires decides where to look:
                // set means the port's own decode loop never reached a poll point
                // and can be changed; clear means the thread was in Celeste's
                // loading code, which cannot. Once per texture, not per pixel.
                Mark(MarkTextureDecode);
                if (trace) Console.WriteLine("[cvtx] step: ReloadCore");
                bool half = HalfScaleWanted();
                int previousHalf = half ? SetHalfScale(1) : 0;
                try
                {
                    ReloadCore(asset);
                    if (trace) Console.WriteLine("[cvtx] step: ReloadCore returned");
                }
                finally
                {
                    if (half) SetHalfScale(previousHalf);
                    Mark(MarkNone);
                }
            }
            catch (Exception e)
            {
                Console.WriteLine("[cvtx] Reload failed for " + SafePath(asset) + ": " + e);
                // Never leave the asset without a texture: a null one throws
                // later, when the scene draws it, on the game thread.
                try
                {
                    if (fTexture != null && fTexture.GetValue(asset) == null)
                    {
                        LoadStub(asset);
                        Console.WriteLine("[cvtx] " + SafePath(asset) + " replaced by a 1x1 stand-in");
                    }
                }
                catch (Exception) { }
            }
        }

        // End-of-chapter art (Celeste loads it on a thread it names
        // COMPLETE_LEVEL) is stored by the driver at half size: the whole set is
        // loaded at once on top of the level, and the Summit's did not fit at
        // full size. It is shown on a 960x544 screen, i.e. at about half scale.
        // complete-full-res.txt turns this off.
        [System.Runtime.InteropServices.DllImport("__Internal", EntryPoint = "GXM_SetTextureHalfScale")]
        static extern int GXM_SetTextureHalfScale(int on);
        static int halfScaleState;   // 0 unknown, 1 on, -1 off/unavailable

        static bool HalfScaleWanted()
        {
            if (halfScaleState < 0 || Thread.CurrentThread.Name != "COMPLETE_LEVEL")
                return false;
            if (halfScaleState == 0)
                halfScaleState = File.Exists("ux0:data/Celeste/complete-full-res.txt") ? -1 : 1;
            return halfScaleState > 0;
        }

        static int SetHalfScale(int on)
        {
            try { return GXM_SetTextureHalfScale(on); }
            catch (Exception) { halfScaleState = -1; return 0; }
        }

        static string SafePath(object asset)
        {
            try { return (string) pPath.GetValue(asset, null); }
            catch { return "<unknown>"; }
        }

        static bool Initialise(object asset)
        {
            if (initialised)
            {
                return usable;
            }
            initialised = true;

            Type vt = asset.GetType();
            pPath = vt.GetProperty("Path");
            fTexture = vt.GetField("Texture");
            fColor = vt.GetField("color", BindingFlags.Instance | BindingFlags.NonPublic);

            // Width/Height live on the VirtualAsset base class.
            pWidth = vt.GetProperty("Width");
            pHeight = vt.GetProperty("Height");

            if (pPath == null || fTexture == null || pWidth == null || pHeight == null)
            {
                Console.WriteLine("[cvtx] VirtualTexture does not have the expected shape; "
                                  + "leaving Monocle's loader in place");
                return false;
            }

            tTexture2D = fTexture.FieldType;
            Assembly fna = tTexture2D.Assembly;
            tGraphicsDevice = fna.GetType("Microsoft.Xna.Framework.Graphics.GraphicsDevice");
            tSurfaceFormat = fna.GetType("Microsoft.Xna.Framework.Graphics.SurfaceFormat");
            tColor = fna.GetType("Microsoft.Xna.Framework.Color");

            mFromStream = tTexture2D.GetMethod("FromStream",
                new Type[] { tGraphicsDevice, typeof(Stream) });
            mSetDataByte = tTexture2D.GetMethod("SetData", new Type[] { typeof(byte[]) })
                           ?? FindSetData(typeof(byte));
            mSetDataColor = FindSetData(tColor);

            // FNA's own escape hatch for uploading from unmanaged memory:
            //   void SetDataPointerEXT (int level, Rectangle? rect, IntPtr data, int dataLength)
            // Bound by name and shape rather than by an exact signature, because
            // Rectangle? is awkward to name through reflection and the parameter
            // list has been stable across the FNA versions this port pins.
            foreach (MethodInfo m in tTexture2D.GetMethods())
            {
                if (m.Name != "SetDataPointerEXT")
                {
                    continue;
                }
                ParameterInfo[] ps = m.GetParameters();
                if (ps.Length == 4 && ps[0].ParameterType == typeof(int) &&
                    ps[2].ParameterType == typeof(IntPtr) &&
                    ps[3].ParameterType == typeof(int))
                {
                    mSetDataPointer = m;
                    break;
                }
            }
            if (mSetDataPointer == null)
            {
                // Not fatal: LoadCvtx falls back to copying through a managed
                // array, which is what this port did until the heap ran out on
                // hardware. Worth saying out loud, because the fallback is the
                // thing that failed.
                Console.WriteLine("[cvtx] SetDataPointerEXT not found; atlases will "
                                  + "be staged through the managed heap");
            }

            usable = tGraphicsDevice != null && tSurfaceFormat != null && mSetDataByte != null;
            if (!usable)
            {
                Console.WriteLine("[cvtx] could not bind FNA's Texture2D API");
            }
            return usable;
        }

        static MethodInfo FindSetData(Type element)
        {
            foreach (MethodInfo m in tTexture2D.GetMethods())
            {
                if (m.Name != "SetData" || !m.IsGenericMethodDefinition)
                {
                    continue;
                }
                ParameterInfo[] ps = m.GetParameters();
                if (ps.Length == 1)
                {
                    return m.MakeGenericMethod(element);
                }
            }
            return null;
        }

        static object Device(object asset)
        {
            if (graphicsDevice != null)
            {
                return graphicsDevice;
            }
            // Engine.Instance.GraphicsDevice -- Monocle.Engine derives from Game.
            Assembly game = asset.GetType().Assembly;
            Type engine = game.GetType("Monocle.Engine");
            object instance = engine.GetProperty("Instance",
                BindingFlags.Public | BindingFlags.Static).GetValue(null, null);
            graphicsDevice = instance.GetType()
                .GetProperty("GraphicsDevice").GetValue(instance, null);
            return graphicsDevice;
        }

        /// Assets to load as a 1x1 stand-in instead of for real, when
        /// ux0:data/Celeste/defer-ending-art.txt exists.
        ///
        /// A MEASUREMENT, NOT A SHIPPABLE MODE. It answers one question: is the
        /// remaining memory shortfall accounted for by art that is resident from
        /// boot but not shown for hours? Celeste builds the Portraits atlas with
        /// AtlasDataFormat.PackerNoAtlas, which creates and loads a VirtualTexture
        /// for every file in the directory, so the ending vignettes (1920x1080,
        /// ~18 MiB) and the credits art (~6 MiB) are resident from the title
        /// screen onward. Measured: 897 live textures holding 111.5 MiB, of which
        /// these are ~24 MiB.
        ///
        /// If the game reaches DONE LOADING with these stubbed, the shortfall is
        /// this art and a residency mechanism is worth building. If it still dies,
        /// the gap is elsewhere and no amount of deferral would have helped. Those
        /// two outcomes need different work, which is why this exists.
        ///
        /// Anything stubbed will render WRONG in the scene that uses it -- there is
        /// no reload path (Monocle.VirtualTexture.Texture is a public field, so
        /// there is no accessor to hook), which is precisely the problem this is
        /// measuring. Hence the marker file, and hence it is off by default.
        static bool DeferredArt(string path)
        {
            if (!deferEndingArt)
            {
                return false;
            }
            // Forward slashes: these come from Monocle as content-relative paths.
            string p = path.Replace('\\', '/');
            if (p.StartsWith("Graphics/Atlases/Portraits/credits/"))
            {
                return true;
            }
            if (!p.StartsWith("Graphics/Atlases/Portraits/"))
            {
                return false;
            }
            string leaf = p.Substring("Graphics/Atlases/Portraits/".Length);
            if (leaf.IndexOf('/') >= 0)
            {
                return false;           // a character portrait directory, needed
            }
            return leaf.StartsWith("final") || leaf.StartsWith("hug");
        }

        static readonly bool deferEndingArt = MarkerExists();

        static bool MarkerExists()
        {
            try
            {
                bool yes = File.Exists("ux0:data/Celeste/defer-ending-art.txt");
                if (yes)
                {
                    Console.WriteLine("[cvtx] defer-ending-art.txt present: ending and "
                                      + "credits art will load as 1x1 stubs and render "
                                      + "WRONG. Diagnostic only.");
                }
                return yes;
            }
            catch (Exception)
            {
                return false;
            }
        }

        /// A 1x1 stand-in, so the field is non-null and drawing does not fault.
        static void LoadStub(object asset)
        {
            object tex = Activator.CreateInstance(tTexture2D,
                new object[] { Device(asset), 1, 1 });
            Array pixels = Array.CreateInstance(tColor, 1);
            pixels.SetValue(Activator.CreateInstance(tColor), 0);
            mSetDataColor.Invoke(tex, new object[] { pixels });
            fTexture.SetValue(asset, tex);
            pWidth.SetValue(asset, 1, null);
            pHeight.SetValue(asset, 1, null);
        }

        static void ReloadCore(object asset)
        {
            string path = (string) pPath.GetValue(asset, null);

            if (!string.IsNullOrEmpty(path) && DeferredArt(path))
            {
                LoadStub(asset);
                return;
            }

            if (string.IsNullOrEmpty(path))
            {
                LoadSolidColour(asset);
                return;
            }

            string ext = Path.GetExtension(path);
            string full = Path.Combine(ContentDirectory(asset), path);
            if (!pathReported)
            {
                // One line per launch: the inputs to every content path. JIT and
                // AOT builds must agree here (docs/llvm-aot.md).
                pathReported = true;
                Type engine = asset.GetType().Assembly.GetType("Monocle.Engine");
                FieldInfo dir = engine.GetField("AssemblyDirectory", BindingFlags.NonPublic | BindingFlags.Static);
                var entry = System.Reflection.Assembly.GetEntryAssembly();
                Console.WriteLine("[cvtx] paths: content=" + ContentDirectory(asset) + " assemblyDir=" +
                    (dir != null ? dir.GetValue(null) : "?") + " entry=" + (entry != null ? entry.Location : "null") +
                    " cwd=" + Environment.CurrentDirectory + " asset=" + path);
            }

            if (ext == ".data")
            {
                string cvtx = Path.ChangeExtension(full, ".cvtx");
                // Where does GFX LOAD's ~28 seconds actually go?
                //
                // 868 textures at ~33ms each is far more than ~20 MiB of data should
                // cost, so the candidates are file-open latency on the memory card,
                // the reflection in LoadCvtx, and the GXM upload. Guessing between
                // them would mean building the wrong fix -- a repacking scheme is a
                // lot of work if the cost is really elsewhere -- so each phase is
                // timed and the totals reported once loading settles.
                // No File.Exists probe: TryLoad returns null when the file is not
                // there, so one directory lookup does the work of two.
                //
                // Measured, which is the only reason this is worth writing down: on
                // hardware the probe alone cost 4021ms across 600 textures -- 6.7ms
                // per call, because a lookup on the memory card is expensive and the
                // port was paying for it twice per texture. Texture loading is 84%
                // filesystem (File.Exists 4021ms, read 14965ms, GPU upload 3565ms at
                // 600 textures), so halving the lookups is real time, not tidiness.
                // Archive first, standalone file second.
                //
                // The archive exists because the per-file cost dominates: 868 opens
                // at ~30ms each against 3.6s of actual GPU upload. Falling back
                // rather than requiring it keeps an older staged tree working and
                // means a missing optimisation is never a missing texture.
                long t1 = Stopwatch.GetTimestamp();
                string rel = path.Replace('\\', '/');
                if (rel.EndsWith(".data"))
                {
                    rel = rel.Substring(0, rel.Length - 5) + ".cvtx";
                }
                CvtxImage img = CvtxPak.Available ? CvtxImage.TryLoadFromPak(rel) : null;
                if (img == null)
                {
                    img = CvtxImage.TryLoad(cvtx);
                    statFromFile += 1;
                    if (img == null)
                    {
                        // Loud, because on a device this cannot succeed afterwards:
                        // the packager stages .cvtx and the archive, never the
                        // game's .data, so LoadData below will throw
                        // FileNotFoundException. That is how the Overworld atlas
                        // killed a run that had otherwise finished loading, and the
                        // stack blamed Monocle's own Reload -- which left it unclear
                        // whether this hook had run at all. This line settles that:
                        // if it appears, the hook ran and could not find the asset;
                        // if the crash happens without it, the hook was bypassed.
                        Console.WriteLine("[cvtx] MISS path='" + path + "' key='"
                                          + rel + "' pak=" + CvtxPak.Available
                                          + " count=" + CvtxPak.Count
                                          + " -- falling back to .data, which is not staged");
                    }
                }
                else
                {
                    statFromPak += 1;
                }
                long t2 = Stopwatch.GetTimestamp();
                statRead += t2 - t1;
                if (img != null)
                {
                    // try/finally, not a using: the payload is unmanaged and its
                    // whole purpose is to be released the instant the GPU has a
                    // copy. Leaking one here would be worse than the managed
                    // array it replaced -- the collector would never reclaim it,
                    // and there are a thousand atlases.
                    try
                    {
                        long t3 = Stopwatch.GetTimestamp();
                        LoadCvtx(asset, img);
                        statUpload += Stopwatch.GetTimestamp() - t3;
                    }
                    finally
                    {
                        img.Free();
                    }
                    statCount += 1;
                    ReportPhases();
                }
                else
                {
                    LoadData(asset, full);
                }
                return;
            }

            if (ext == ".png")
            {
                using (FileStream fs = File.OpenRead(full))
                {
                    fTexture.SetValue(asset,
                        mFromStream.Invoke(null, new object[] { Device(asset), fs }));
                }
                return;
            }

            Console.WriteLine("[cvtx] unsupported texture extension '" + ext + "' for " + path);
        }

        static bool pathReported;

        static string ContentDirectory(object asset)
        {
            Type engine = asset.GetType().Assembly.GetType("Monocle.Engine");
            PropertyInfo p = engine.GetProperty("ContentDirectory",
                BindingFlags.Public | BindingFlags.Static);
            return p != null ? (string) p.GetValue(null, null) : "Content";
        }

        static void LoadSolidColour(object asset)
        {
            int w = (int) pWidth.GetValue(asset, null);
            int h = (int) pHeight.GetValue(asset, null);
            object tex = Activator.CreateInstance(tTexture2D,
                new object[] { Device(asset), w, h });

            Array pixels = Array.CreateInstance(tColor, w * h);
            object colour = fColor != null ? fColor.GetValue(asset)
                                           : Activator.CreateInstance(tColor);
            for (int i = 0; i < pixels.Length; i++)
            {
                pixels.SetValue(colour, i);
            }
            mSetDataColor.Invoke(tex, new object[] { pixels });
            fTexture.SetValue(asset, tex);
        }

        static long statRead, statUpload;
        static int statFromPak, statFromFile;
        static int statCount;
        static int statReported;

        /// Log the phase split every 200 textures.
        ///
        /// Periodically rather than at the end, because "the end" of texture loading
        /// is not a point this code can observe -- and a run that stalls partway
        /// still yields the numbers, which matters given how many runs stall.
        static void ReportPhases()
        {
            if (statCount - statReported < 200)
            {
                return;
            }
            statReported = statCount;
            double f = Stopwatch.Frequency / 1000.0;   // ticks per millisecond
            Console.WriteLine("[cvtx] phases after " + statCount + " textures: "
                              + "pak " + statFromPak + "/file " + statFromFile + ", "
                              + "read+decode " + (long) (statRead / f) + "ms, "
                              + "GPU upload " + (long) (statUpload / f) + "ms");
        }

        static void LoadCvtx(object asset, CvtxImage img)
        {
            // The whole point: hand the block-compressed payload straight to the
            // GPU. width/height are the logical dimensions, which is what
            // Texture2D must report -- Monocle's sprite rectangles and
            // SpriteBatch's UV maths are in those coordinates.
            object format = Enum.Parse(tSurfaceFormat, SurfaceFormatName(img.Format));
            object tex = Activator.CreateInstance(tTexture2D,
                new object[] { Device(asset), img.Width, img.Height, false, format });

            // Upload level 0 straight from unmanaged memory. Only level 0: the
            // texture is created with mipMap:false, so that is all it has room
            // for, and the container may carry further levels.
            if (mSetDataPointer != null)
            {
                mSetDataPointer.Invoke(tex, new object[] {
                    0, null, img.Payload, img.Level0Length
                });
            }
            else
            {
                byte[] copy = new byte[img.Level0Length];
                Marshal.Copy(img.Payload, copy, 0, img.Level0Length);
                mSetDataByte.Invoke(tex, new object[] { copy });
            }
            fTexture.SetValue(asset, tex);
            pWidth.SetValue(asset, img.Width, null);
            pHeight.SetValue(asset, img.Height, null);
        }

        static string SurfaceFormatName(CvtxFormat f)
        {
            switch (f)
            {
                case CvtxFormat.Ubc1: return "Dxt1";
                case CvtxFormat.Ubc3: return "Dxt5";
                default:              return "Color";
            }
        }

        static void LoadData(object asset, string full)
        {
            int w, h;
            byte[] rgba = DataImage.Decode(full, out w, out h);
            object tex = Activator.CreateInstance(tTexture2D,
                new object[] { Device(asset), w, h });
            mSetDataByte.Invoke(tex, new object[] { rgba });
            fTexture.SetValue(asset, tex);
            pWidth.SetValue(asset, w, null);
            pHeight.SetValue(asset, h, null);
        }
    }
}
