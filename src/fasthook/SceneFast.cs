// Monocle.Scene.OnInterval(float, float), as compiled code. Hazards and effects
// call it every step (Farewell's 299 lightning blocks once or twice each,
// visible crystal spinners up to three times), previously through a
// JIT-compiled generated hook. The game's float arithmetic, with Math.Floor
// replaced by the same exact floor the generated hook uses
// (src/contenthook/SceneIntervals.cs, checked against Math.Floor for signed
// zero, large and non-finite values).
using System;
using Monocle;

namespace CelesteVita.Fast
{
    public static class SceneFast
    {
        static double Floor(double value)
        {
            if (value != 0 && value >= int.MinValue && value < int.MaxValue)
            {
                int integer = (int) value;
                return value < integer ? (double) integer - 1 : integer;
            }
            return Math.Floor(value);
        }

        public static bool OnInterval(Scene self, float interval, float offset)
        {
            return Floor((self.TimeActive - offset - Engine.DeltaTime) / interval) < Floor((self.TimeActive - offset) / interval);
        }
    }
}
