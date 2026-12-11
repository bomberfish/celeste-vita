// Kill the character on purpose, to exercise the death and respawn path.
//
// WHY THIS EXISTS SEPARATELY FROM StateProbe. The probe's contract is that it
// only reads -- nothing in it may change game state -- and this deliberately
// does the opposite, so it does not belong there. It is also inert unless a
// marker file exists, so a normal run behaves exactly as if this file were not
// linked in, the same arrangement scripted input uses.
//
// WHY NOT SCRIPT IT WITH INPUT. That was tried, twice, and the honest answer is
// that it is the wrong tool for this goal. What needs exercising is the death and
// respawn CODE PATH -- Level.Reload, the respawn wipe through the second hires
// target, the retry cycle's render-target churn, and what a death sound does to
// the mixer's voice accounting. Reaching that by playing the game requires
// solving level traversal first: a scripted run gets stuck on the Prologue's
// opening screen, which is a tutorial campsite and appears to contain no hazard
// at all, so no input sequence confined to it can ever produce a death. Solving
// Celeste's geometry is a prerequisite for a test that does not need it.
//
// WHAT THIS DOES AND DOES NOT PROVE. Player.Die is the same entry point a real
// death goes through -- spikes and pits call it -- so everything downstream of it
// is genuinely exercised. What is NOT exercised is the trigger: no hazard
// collision, no fall detection. A pass here means "the port survives a death and
// respawns correctly", not "hazards kill the character correctly".
//
// READING THE RESULT. The state probe's deaths= counter rises on the death and
// then goes back to zero, along with the level timer. That is Celeste's own
// behaviour, not a fault in the port: Level.Reload clears the timer and the death
// count when the player dies on the first level of a run with no checkpoint
// reached and nothing collected, so an early death restarts the attempt clean. The
// Prologue's opening room -- where this test runs -- is that case. Do not "fix"
// it. What to check instead is that the level keeps running, the character
// respawns and stays controllable, and no driver error or managed exception
// appears.
//
// A CAVEAT ABOUT THIS TEST, not about the port. Die() is invoked from this
// facility's own background thread, not from the game thread, and Celeste's entity
// code is not thread-safe -- it assumes it runs inside Update. Three deaths ran
// cleanly, so this is not merely theoretical bad luck, but it is unsound by
// construction: the character could be mutated in the middle of the game's own
// update or render pass. The consequence for reading a result is what matters --
// **a crash or corruption seen during this test may be the test's fault rather
// than the port's**, so confirm anything alarming by a route that does not
// involve this file before filing it against the port.
//
// Doing it properly means deferring the call to the game thread: raise a flag
// here and have something that already runs inside Update act on it. There is no
// such hook in the port today (the content hook's Reload runs on whichever thread
// is loading textures, which is not reliably the game thread either), so this is
// left as it is, documented, rather than made to look safe.
//
// USAGE: create ux0:data/Celeste/autodie.txt. Optionally put a number in it --
// seconds to wait after a level becomes playable, default 12 -- and a second
// number for how many deaths to trigger, default 3, spaced 8 seconds apart.

using System;
using System.Collections;
using System.Reflection;
using System.Threading;

namespace CelesteVita
{
    public static class DeathTest
    {
        const string Marker = "ux0:data/Celeste/autodie.txt";

        static bool started;
        static double delaySeconds = 12.0;
        static int wantDeaths = 3;

        /// Idempotent; called from the content hook alongside the state probe.
        public static void Start()
        {
            if (started)
            {
                return;
            }
            started = true;

            string text;
            try
            {
                if (!System.IO.File.Exists(Marker))
                {
                    return;         // inert, which is the shipped behaviour
                }
                text = System.IO.File.ReadAllText(Marker);
            }
            catch (Exception)
            {
                return;
            }

            // Two optional numbers, whitespace separated. Anything unparseable
            // leaves the default rather than failing: this is a test knob, and
            // refusing to run because a config file has a typo helps nobody.
            string[] parts = text.Split(new char[] { ' ', '\t', '\r', '\n' },
                                        StringSplitOptions.RemoveEmptyEntries);
            if (parts.Length > 0)
            {
                double d;
                if (double.TryParse(parts[0], out d) && d >= 0.0)
                {
                    delaySeconds = d;
                }
            }
            if (parts.Length > 1)
            {
                int n;
                if (int.TryParse(parts[1], out n) && n > 0)
                {
                    wantDeaths = n;
                }
            }

            Console.WriteLine("[deathtest] armed: first death " + delaySeconds
                              + "s after a level is playable, " + wantDeaths
                              + " total, 8s apart");
            try
            {
                Thread t = new Thread(Loop);
                t.IsBackground = true;
                t.Name = "CV_DEATH_TEST";
                t.Start();
            }
            catch (Exception e)
            {
                Console.WriteLine("[deathtest] could not start: " + e.Message);
            }
        }

        static void Loop()
        {
            // Two seconds, matching the state probe, and for the same reason: a
            // managed thread waking frequently and calling into reflection is
            // implicated in a suspend race in this port's runtime (see
            // docs/mono-port.md weakness 0). A test facility must not be the thing
            // that breaks the run it is measuring.
            const int TickMs = 2000;
            double waited = 0.0;
            int done = 0;

            for (;;)
            {
                Thread.Sleep(TickMs);

                object player = FindPlayer();
                if (player == null)
                {
                    // Not in a level, or mid-reload. The clock only runs while
                    // there is something to kill, so the delay means "playable
                    // time", not wall clock since boot.
                    continue;
                }

                waited += TickMs / 1000.0;
                double due = delaySeconds + done * 8.0;
                if (waited < due)
                {
                    continue;
                }

                if (done >= wantDeaths)
                {
                    Console.WriteLine("[deathtest] done: " + done
                                      + " death(s) triggered; the level is still running");
                    return;
                }

                done += 1;
                Kill(player, done);
            }
        }

        static void Kill(object player, int n)
        {
            try
            {
                // Player.Die(Vector2 direction, bool evenIfInvincible = false,
                //            bool registerDeathInStats = true). The overload list
                // has varied across Celeste versions, so pick by name and shape
                // rather than by an exact signature.
                MethodInfo die = null;
                foreach (MethodInfo m in player.GetType().GetMethods(
                             BindingFlags.Public | BindingFlags.NonPublic |
                             BindingFlags.Instance))
                {
                    if (m.Name != "Die")
                    {
                        continue;
                    }
                    ParameterInfo[] ps = m.GetParameters();
                    if (ps.Length >= 1 && ps[0].ParameterType.Name == "Vector2")
                    {
                        die = m;
                        break;
                    }
                }
                if (die == null)
                {
                    Console.WriteLine("[deathtest] no Player.Die(Vector2 ...) found");
                    return;
                }

                ParameterInfo[] pars = die.GetParameters();
                object[] args = new object[pars.Length];
                args[0] = Activator.CreateInstance(pars[0].ParameterType);  // zero
                for (int i = 1; i < pars.Length; i++)
                {
                    // Defaults where the method has them, otherwise the type's
                    // zero -- which for the two known bool parameters is the
                    // ordinary "a real death, counted in stats" case.
                    args[i] = pars[i].HasDefaultValue
                        ? pars[i].DefaultValue
                        : (pars[i].ParameterType.IsValueType
                           ? Activator.CreateInstance(pars[i].ParameterType) : null);
                }

                Console.WriteLine("[deathtest] triggering death " + n
                                  + " via Player.Die(" + pars.Length + " args)");
                die.Invoke(player, args);
            }
            catch (Exception e)
            {
                Exception inner = e is TargetInvocationException && e.InnerException != null
                    ? e.InnerException : e;
                Console.WriteLine("[deathtest] Die threw: " + inner.GetType().Name
                                  + ": " + inner.Message);
            }
        }

        /// The live Player entity, or null when not in a playable level.
        static object FindPlayer()
        {
            try
            {
                Type tEngine = null;
                foreach (Assembly a in AppDomain.CurrentDomain.GetAssemblies())
                {
                    tEngine = a.GetType("Monocle.Engine");
                    if (tEngine != null)
                    {
                        break;
                    }
                }
                if (tEngine == null)
                {
                    return null;
                }
                PropertyInfo sceneProp = tEngine.GetProperty("Scene",
                    BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Static);
                object scene = sceneProp == null ? null : sceneProp.GetValue(null, null);
                if (scene == null || scene.GetType().FullName != "Celeste.Level")
                {
                    return null;
                }
                PropertyInfo entsProp = scene.GetType().GetProperty("Entities",
                    BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance);
                IEnumerable ents = entsProp == null
                    ? null : entsProp.GetValue(scene, null) as IEnumerable;
                if (ents == null)
                {
                    return null;
                }
                foreach (object e in ents)
                {
                    if (e != null && e.GetType().FullName == "Celeste.Player")
                    {
                        return e;
                    }
                }
                return null;
            }
            catch (Exception)
            {
                return null;
            }
        }
    }
}
