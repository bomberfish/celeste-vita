// Celeste.WindSnowFG.Render (Summit's foreground snow), as compiled code.
//
// 240 flakes per frame, each one a dictionary lookup of the same atlas texture
// (GFX.Game["particles/snow"]), two camera property reads, two float modulos
// and a rotated draw that recomputes sin and cos of the same angle -- about
// 1.8 ms of a Summit frame. Here the texture is looked up once (when the first
// flake is drawn, so a missing texture throws where it did before), the camera
// position is read once, and the shared rotation's sine and cosine are computed
// once; every flake's position arithmetic, the draw count and the draw order are
// the game's, so each queued vertex is identical.
using Celeste;
using Microsoft.Xna.Framework;
using Microsoft.Xna.Framework.Graphics;
using Monocle;

namespace CelesteVita.Fast
{
    public static class WindSnowFast
    {
        public static void Render(WindSnowFG self, Scene scene)
        {
            if (self.Alpha <= 0f)
                return;
            Color color = self.Color * self.visibleFade * self.Alpha;
            Level level = scene as Level;
            Vector2[] array = self.positions;
            int num = (int) ((level.Wind.Y == 0f) ? ((float) array.Length) : ((float) array.Length * 0.6f));
            Camera camera = level.Camera;
            float shiftY = camera.Y + self.CameraOffset.Y, shiftX = camera.X + self.CameraOffset.X;
            float loopHeight = self.loopHeight, loopWidth = self.loopWidth;
            MTexture texture = null;
            SpriteBatch batch = null;
            Texture2D texture2D = null;
            Rectangle clip = default(Rectangle);
            Vector2 origin = default(Vector2), scale = self.scale;
            float sin = 0f, cos = 0f;
            int drawn = 0;
            for (int i = 0; i < array.Length; i++)
            {
                Vector2 position = array[i];
                position.Y -= shiftY;
                position.Y %= loopHeight;
                if (position.Y < 0f)
                    position.Y += loopHeight;
                position.X -= shiftX;
                position.X %= loopWidth;
                if (position.X < 0f)
                    position.X += loopWidth;
                if (drawn < num)
                {
                    if (texture == null)
                    {
                        texture = GFX.Game["particles/snow"];
                        batch = Monocle.Draw.SpriteBatch;
                        texture2D = texture.Texture.Texture;
                        clip = texture.ClipRect;
                        origin = texture.Center - texture.DrawOffset;   // MTexture.DrawCentered
                        SpriteBatchFast.SinCosOf(self.rotation, out sin, out cos);
                    }
                    SpriteBatchFast.DrawVectorRotated(batch, texture2D, position, clip, color, sin, cos, origin,
                        scale, SpriteEffects.None, 0f);
                }
                drawn++;
            }
        }
    }
}
