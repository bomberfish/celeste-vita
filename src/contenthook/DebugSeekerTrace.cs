// Debug-slot-only frame capture. Buffer samples in RAM, then write once after
// measurement so diagnostic file I/O cannot become a charging Seeker's stall.
using System;
using System.Collections;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Linq.Expressions;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Text;

namespace CelesteVita
{
    public static class DebugSeekerTrace
    {
        const BindingFlags Fields = BindingFlags.Public | BindingFlags.NonPublic |
                                    BindingFlags.Instance | BindingFlags.Static;
        const int Capacity = 4096;
        const int Columns = 24;
        static readonly uint[] timing = new uint[Columns];
        static readonly uint[] samples = new uint[Capacity * Columns];
        static readonly float[,] state = new float[Capacity, 11];
        static Func<object, int> attacking;
        static Func<object, float> playerX, playerY;
        static Func<float> timeRate, anxiety;
        static object currentScene, player;
        static IList seekers;
        static long start, previous;
        static int count;
        static bool done, repeat;
        static Action<object, float, float> movePlayer, moveSeeker, stopPlayer, stopSeeker;
        static Action<object, int> seekerState;
        static int cycle = -1;
        static float phase;

        static Action<object, float, float> WriteVector(Type type, string member)
        {
            var input = Expression.Parameter(typeof(object), "instance");
            var x = Expression.Parameter(typeof(float), "x");
            var y = Expression.Parameter(typeof(float), "y");
            var field = type.GetField(member, Fields);
            return Expression.Lambda<Action<object, float, float>>(
                Expression.Assign(Expression.Field(Expression.Convert(input, type), field),
                    Expression.New(field.FieldType.GetConstructor(new[] { typeof(float), typeof(float) }), x, y)),
                input, x, y).Compile();
        }

        static void PlaceFixture(float seconds)
        {
            if (!repeat) return;
            int nextCycle = (int) (seconds / 3f);
            phase = seconds - nextCycle * 3f;
            // This deliberately synthetic fixture keeps the target and camera in
            // one chamber. Seekers still use their real charge, collision and FX.
            movePlayer(player, 6556f + 20f * (float) Math.Sin(phase * 3f), 1336f);
            stopPlayer(player, 0f, 0f);
            if (cycle == nextCycle) return;
            cycle = nextCycle;
            for (int i = 0; i < 2; i++)
            {
                moveSeeker(seekers[i], i == 0 ? 6500f : 6640f, 1328f);
                stopSeeker(seekers[i], 0f, 0f);
                seekerState(seekers[i], 0);
                seekerState(seekers[i], 3);
            }
        }

        [DllImport("__Internal", CallingConvention = CallingConvention.Cdecl)]
        static extern int vita_managed_prof_frame([Out] uint[] values, int count);

        static Func<object, T> Read<T>(Type type, string member)
        {
            var input = Expression.Parameter(typeof(object), "instance");
            Expression value = Expression.PropertyOrField(Expression.Convert(input, type), member);
            return Expression.Lambda<Func<object, T>>(value, input).Compile();
        }

        static Func<float> ReadStatic(Type type, string member)
        {
            var field = type.GetField(member, Fields);
            return Expression.Lambda<Func<float>>(Expression.Field(null, field)).Compile();
        }

        static object Get(object value, string member)
        {
            Type type = value.GetType();
            FieldInfo field = type.GetField(member, Fields);
            return field != null ? field.GetValue(value) :
                type.GetProperty(member, Fields).GetValue(value, null);
        }

        public static void Tick(Assembly game, object scene)
        {
            if (done || scene == null || scene.GetType().FullName != "Celeste.Level")
                return;
            if (currentScene == null)
            {
                object save = game.GetType("Celeste.SaveData", true)
                    .GetField("Instance", Fields).GetValue(null);
                if (save == null || !(bool) Get(save, "DebugMode") || (int) Get(save, "FileSlot") != 4)
                    throw new InvalidOperationException("Frame capture requires the debug save");
                var tracked = (IDictionary) Get(Get(scene, "Tracker"), "Entities");
                Type seekerType = game.GetType("Celeste.Seeker", true);
                IList players = (IList) tracked[game.GetType("Celeste.Player", true)];
                seekers = (IList) tracked[seekerType];
                if (players.Count == 0 || seekers.Count == 0)
                    return;
                player = players[0];
                var input = Expression.Parameter(typeof(object), "seeker");
                attacking = Expression.Lambda<Func<object, int>>(
                    Expression.Condition(Expression.Property(Expression.Convert(input, seekerType), "Attacking"),
                        Expression.Constant(1), Expression.Constant(0)), input).Compile();
                playerX = Read<float>(player.GetType(), "X");
                playerY = Read<float>(player.GetType(), "Y");
                timeRate = ReadStatic(game.GetType("Monocle.Engine", true), "TimeRate");
                anxiety = ReadStatic(game.GetType("Celeste.Distort", true), "anxiety");
                repeat = File.ReadAllText("ux0:data/Celeste/debug-seeker-trace.txt").Trim() == "repeat";
                if (repeat)
                {
                    object session = Get(scene, "Session");
                    if ((string) Get(session, "Level") != "e-07" || seekers.Count != 2)
                        throw new InvalidOperationException("Charge fixture requires Temple e-07 and two Seekers");
                    movePlayer = WriteVector(player.GetType(), "Position");
                    stopPlayer = WriteVector(player.GetType(), "Speed");
                    moveSeeker = WriteVector(seekerType, "Position");
                    stopSeeker = WriteVector(seekerType, "Speed");
                    var value = Expression.Parameter(typeof(int), "state");
                    var machine = Expression.Field(Expression.Convert(input, seekerType),
                        seekerType.GetField("State", Fields));
                    seekerState = Expression.Lambda<Action<object, int>>(
                        Expression.Assign(Expression.Property(machine, "State"), value), input, value).Compile();
                }
                currentScene = scene;
                start = previous = Stopwatch.GetTimestamp();
                PlaceFixture(0f);
                vita_managed_prof_frame(timing, Columns);
                Console.WriteLine("[seeker-trace] recording 45 seconds; buffered frame timings");
                return;
            }
            if (!ReferenceEquals(scene, currentScene))
            {
                done = true;
                throw new InvalidOperationException("Scene changed during frame capture");
            }
            long now = Stopwatch.GetTimestamp();
            int profile = vita_managed_prof_frame(timing, Columns);
            int charges = 0;
            for (int i = 0; i < seekers.Count; i++)
                charges += attacking(seekers[i]);
            state[count, 0] = (float) ((now - start) * 1000.0 / Stopwatch.Frequency);
            state[count, 1] = (float) ((now - previous) * 1000.0 / Stopwatch.Frequency);
            state[count, 2] = charges;
            state[count, 3] = timeRate();
            state[count, 4] = anxiety();
            state[count, 5] = playerX(player);
            state[count, 6] = playerY(player);
            state[count, 7] = seekers.Count;
            state[count, 8] = profile;
            state[count, 9] = cycle;
            state[count, 10] = phase;
            Array.Copy(timing, 0, samples, count * Columns, Columns);
            previous = now;
            count++;
            if (state[count - 1, 0] < 45000 && count < Capacity)
            {
                PlaceFixture(state[count - 1, 0] / 1000f);
                return;
            }
            done = true;
            var output = new StringBuilder("ms,frame_ms,attacking,time_rate,anxiety,x,y,seekers,profile,cycle,phase");
            foreach (string name in new[] { "update", "draw", "seeker", "sight", "attack", "search",
                "audio", "distort", "trail", "eyes", "find", "grid" })
                output.Append(',').Append(name).Append("_us,").Append(name).Append("_calls");
            output.AppendLine();
            for (int row = 0; row < count; row++)
            {
                for (int column = 0; column < 11; column++)
                {
                    if (column != 0) output.Append(',');
                    output.Append(state[row, column].ToString("F3", CultureInfo.InvariantCulture));
                }
                for (int column = 0; column < Columns; column++)
                    output.Append(',').Append(samples[row * Columns + column]);
                output.AppendLine();
            }
            File.WriteAllText("ux0:data/Celeste/seeker-trace.csv", output.ToString());
            Console.WriteLine("[seeker-trace] complete: " + count + " frames");
        }
    }
}
