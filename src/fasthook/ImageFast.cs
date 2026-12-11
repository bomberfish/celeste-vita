// Monocle's Image.Render and the crystal spinner outline, as compiled code.
//
// Image.Render is MTexture.Draw is SpriteBatch.Draw: three calls, each passing
// several Vector2/Color/Rectangle? structs by value, for every image in the game.
// Here the render position, origin and source rectangle are formed with the same
// Vector2 operators and handed straight to the compiled Draw, so each image
// produces the same vertices as before.
//
// CrystalStaticSpinner's Border draws every image of its spinner and connector
// filler four times in black at one-pixel offsets, by temporarily changing each
// Image's Color and Position and calling Render. The replacement computes the
// same four render positions and draws them without touching the Image, which
// ends in the same state either way.
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Runtime.CompilerServices;
using Celeste;
using Microsoft.Xna.Framework;
using Microsoft.Xna.Framework.Graphics;
using Monocle;

namespace CelesteVita.Fast
{
    public static class ImageFast
    {
        // One silhouette sprite per image instead of four offset copies
        // (OutlineAtlas). Off while the installer compares vertices against the
        // game's four-pass outline; enabled afterwards by crystal-silhouette.txt.
        public static bool Silhouettes;
        static readonly Type ImageType = typeof(Image), SpriteType = typeof(Sprite);

        // decal-cull.txt: skip images that cannot reach the render target.
        public static bool CullOffTarget;

        // True when a circle around `position` enclosing the image's quad (any
        // rotation) lies wholly outside the current render target: the viewport
        // mapped back through the batch transform (scale and translation only),
        // widened by two pixels. False whenever that cannot be established.
        static bool OffTarget(SpriteBatch batch, Vector2 position, MTexture texture, Image image)
        {
            if (batch.GraphicsDevice == null)
                return false;
            Matrix m = batch.transformMatrix;
            if (m.M12 != 0f || m.M21 != 0f || m.M11 <= 0f || m.M22 <= 0f || m.M14 != 0f || m.M24 != 0f || m.M44 != 1f)
                return false;
            Viewport viewport = batch.GraphicsDevice.Viewport;
            Vector2 origin = image.Origin - texture.DrawOffset;
            float sx = Math.Abs(image.Scale.X), sy = Math.Abs(image.Scale.Y);
            float x0 = -origin.X * sx, x1 = (texture.ClipRect.Width - origin.X) * sx;
            float y0 = -origin.Y * sy, y1 = (texture.ClipRect.Height - origin.Y) * sy;
            float rx = Math.Max(Math.Abs(x0), Math.Abs(x1)), ry = Math.Max(Math.Abs(y0), Math.Abs(y1));
            float r = (float) Math.Sqrt(rx * rx + ry * ry) + 2f;
            if (float.IsNaN(r) || float.IsInfinity(r) || float.IsNaN(position.X) || float.IsNaN(position.Y))
                return false;
            float left = (0f - m.M41) / m.M11, right = (viewport.Width - m.M41) / m.M11;
            float top = (0f - m.M42) / m.M22, bottom = (viewport.Height - m.M42) / m.M22;
            return position.X + r < left || position.X - r > right || position.Y + r < top || position.Y - r > bottom;
        }

        public static void Render(Image self)
        {
            MTexture texture = self.Texture;
            if (texture != null)
            {
                Entity entity = self.Entity;
                Vector2 position = ((entity == null) ? Vector2.Zero : entity.Position) + self.Position;
                if (CullOffTarget && OffTarget(Monocle.Draw.SpriteBatch, position, texture, self))
                    return;
                SpriteBatchFast.DrawVector(Monocle.Draw.SpriteBatch, texture.Texture.Texture, position,
                    texture.ClipRect, self.Color, self.Rotation, self.Origin - texture.DrawOffset, self.Scale,
                    self.Effects, 0f);
            }
        }

        // entity-timing diagnostic: where the outline's time goes.
        public static long BorderTicks, Borders, OutlineImages, LookupTicks, DrawTicks;

        public static void CrystalBorderRender(CrystalStaticSpinner.Border self)
        {
            if (ListsFast.Timing)
            {
                long t0 = Stopwatch.GetTimestamp();
                CrystalBorderRenderCore(self);
                BorderTicks += Stopwatch.GetTimestamp() - t0;
                Borders++;
                return;
            }
            CrystalBorderRenderCore(self);
        }

        static void CrystalBorderRenderCore(CrystalStaticSpinner.Border self)
        {
            Entity[] drawing = self.drawing;
            if (drawing[0].Visible)
            {
                Outline(drawing[0]);
                Outline(drawing[1]);
            }
        }

        static void Outline(Entity entity)
        {
            if (entity == null)
                return;
            List<Component> components = entity.Components.components;
            SpriteBatch batch = Monocle.Draw.SpriteBatch;
            Color black = Color.Black;
            for (int i = 0; i < components.Count; i++)
            {
                Image image = components[i] as Image;
                if (image == null)
                    continue;
                MTexture texture = image.Texture;
                // Image.Render is virtual; only plain Images are drawn here.
                Type type = image.GetType();
                if (texture == null || (type != ImageType && type != SpriteType))
                {
                    if (texture != null)
                        OutlineSlow(image);
                    continue;
                }
                Entity owner = image.Entity;
                Vector2 basePosition = (owner == null) ? Vector2.Zero : owner.Position;
                Vector2 position = image.Position;
                Texture2D texture2D = texture.Texture.Texture;
                Rectangle clip = texture.ClipRect;
                Vector2 origin = image.Origin - texture.DrawOffset;
                Vector2 scale = image.Scale;
                float rotation = image.Rotation;
                SpriteEffects effects = image.Effects;
                Texture2D silhouette = null;
                Rectangle cell = default(Rectangle);
                bool timing = ListsFast.Timing;
                long l0 = timing ? Stopwatch.GetTimestamp() : 0;
                bool found = Silhouettes && SpriteBatchFast.IsQuarterTurn(rotation) &&
                    (scale.X == 1f || scale.X == -1f) && (scale.Y == 1f || scale.Y == -1f) &&
                    OutlineAtlas.TryGet(texture, out silhouette, out cell);
                if (timing) { LookupTicks += Stopwatch.GetTimestamp() - l0; OutlineImages++; }
                if (found)
                {
                    long d0 = timing ? Stopwatch.GetTimestamp() : 0;
                    SpriteBatchFast.DrawVector(batch, silhouette, basePosition + position, cell, black, rotation,
                        origin + Vector2.One, scale, effects, 0f);
                    if (timing) DrawTicks += Stopwatch.GetTimestamp() - d0;
                    continue;
                }
                SpriteBatchFast.DrawVector(batch, texture2D, basePosition + (position + new Vector2(0f, -1f)), clip,
                    black, rotation, origin, scale, effects, 0f);
                SpriteBatchFast.DrawVector(batch, texture2D, basePosition + (position + new Vector2(0f, 1f)), clip,
                    black, rotation, origin, scale, effects, 0f);
                SpriteBatchFast.DrawVector(batch, texture2D, basePosition + (position + new Vector2(-1f, 0f)), clip,
                    black, rotation, origin, scale, effects, 0f);
                SpriteBatchFast.DrawVector(batch, texture2D, basePosition + (position + new Vector2(1f, 0f)), clip,
                    black, rotation, origin, scale, effects, 0f);
            }
        }

        // The game's own sequence, for an Image subclass with its own Render.
        [MethodImpl(MethodImplOptions.NoInlining)]
        static void OutlineSlow(Image image)
        {
            Color color = image.Color;
            Vector2 position = image.Position;
            image.Color = Color.Black;
            image.Position = position + new Vector2(0f, -1f);
            image.Render();
            image.Position = position + new Vector2(0f, 1f);
            image.Render();
            image.Position = position + new Vector2(-1f, 0f);
            image.Render();
            image.Position = position + new Vector2(1f, 0f);
            image.Render();
            image.Color = color;
            image.Position = position;
        }
    }
}
