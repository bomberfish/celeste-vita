// Celeste.SeekerBarrier.Render with off-view particles skipped.
//
// A barrier draws one 1x1 pixel sprite per particle, width * height / 16 of
// them, every frame, wherever the camera is: about 4 ms of Farewell's final room.
// This is the game's Render, except that a particle whose pixel lies wholly
// outside the camera's view is not submitted (it would contribute no pixels),
// and the pixel draw goes straight to the compiled SpriteBatch path with the
// arguments MTexture.Draw(position, Vector2.Zero, color) passes. The flash
// rectangle is drawn exactly as before.
using System.Collections.Generic;
using Celeste;
using Microsoft.Xna.Framework;
using Microsoft.Xna.Framework.Graphics;
using Monocle;

namespace CelesteVita.Fast
{
    public static class SeekerBarrierFast
    {
        const float Margin = 4f;

        public static void Render(SeekerBarrier self)
        {
            Color color = Color.White * 0.5f;
            MTexture pixel = Monocle.Draw.Pixel;
            SpriteBatch batch = Monocle.Draw.SpriteBatch;
            Texture2D texture = pixel.Texture.Texture;
            Rectangle clip = pixel.ClipRect;
            Vector2 origin = Vector2.Zero - pixel.DrawOffset;
            Vector2 position = self.Position;
            float left = float.NegativeInfinity, right = float.PositiveInfinity;
            float top = float.NegativeInfinity, bottom = float.PositiveInfinity;
            Level level = self.Scene as Level;
            float l, r, t, b;
            if (level != null && ViewBounds.Get(level.Camera, out l, out r, out t, out b))
            {
                left = l - Margin; right = r + Margin;
                top = t - Margin; bottom = b + Margin;
            }
            List<Vector2> particles = self.particles;
            int version = particles._version;
            for (int i = 0; ; i++)
            {
                if (version != particles._version)
                    throw new System.InvalidOperationException("Collection was modified; enumeration operation may not execute.");
                if (i >= particles._size)
                    break;
                Vector2 at = position + particles._items[i];
                if (at.X + 1f < left || at.X > right || at.Y + 1f < top || at.Y > bottom)
                    continue;
                SpriteBatchFast.DrawScalar(batch, texture, at, clip, color, 0f, origin, 1f, SpriteEffects.None, 0f);
            }
            if (self.Flashing)
                Monocle.Draw.Rect(self.Collider, Color.White * self.Flash * 0.5f);
        }
    }
}
