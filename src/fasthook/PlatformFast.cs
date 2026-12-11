// Celeste.Platform.MoveH(float) and MoveV(float), as compiled code: every solid
// and jump-through calls them each step (Solid.Update with zero speed, every
// floating-block move); in Farewell's final room about 450 calls per step,
// previously through a JIT-compiled generated hook. The game's body, with
// Math.Round replaced by the same exact round-half-to-even the generated hook
// uses (src/contenthook/PlatformRounding.cs, checked against Math.Round,
// including signed zero and out-of-range values), so compiled code never calls
// into the runtime for rounding.
using System;
using Celeste;
using Monocle;

namespace CelesteVita.Fast
{
    public static class PlatformFast
    {
        static double Round(double value)
        {
            if (value >= int.MinValue + 1.0 && value <= int.MaxValue - 1.0)
            {
                int integer = (int) value;
                double fraction = value - integer;
                if (fraction > 0.5 || (fraction == 0.5 && (integer & 1) != 0))
                    return integer + 1.0;
                if (fraction < -0.5 || (fraction == -0.5 && (integer & 1) != 0))
                    return integer - 1.0;
                return integer == 0 ? value * 0.0 : integer;
            }
            return Math.Round(value);
        }

        public static void MoveH(Platform self, float moveH)
        {
            if (Engine.DeltaTime == 0f)
                self.LiftSpeed.X = 0f;
            else
                self.LiftSpeed.X = moveH / Engine.DeltaTime;
            self.movementCounter.X += moveH;
            int num = (int) Round(self.movementCounter.X);
            if (num != 0)
            {
                self.movementCounter.X -= num;
                self.MoveHExact(num);
            }
        }

        public static void MoveV(Platform self, float moveV)
        {
            if (Engine.DeltaTime == 0f)
                self.LiftSpeed.Y = 0f;
            else
                self.LiftSpeed.Y = moveV / Engine.DeltaTime;
            self.movementCounter.Y += moveV;
            int num = (int) Round(self.movementCounter.Y);
            if (num != 0)
            {
                self.movementCounter.Y -= num;
                self.MoveVExact(num);
            }
        }
    }
}
