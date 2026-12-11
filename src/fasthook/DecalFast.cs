// Celeste.Decal.Render, with off-screen plain decals skipped.
//
// Decals never check visibility: a long room draws every one of them, every
// frame (425 in Summit g-01, about 3 ms). Render here is the game's sequence --
// parallax and wave offsets applied to Position, the entity's components
// rendered, Position restored -- except that when the only visible component is
// the plain decal image, and the frame it would draw lies entirely outside the
// camera's view, the component render is skipped. A sprite wholly outside the
// gameplay target contributes no pixels, so the frame is unchanged. Rotated
// cameras, other components and other scenes always draw.
using System;
using System.Collections.Generic;
using Celeste;
using Microsoft.Xna.Framework;
using Monocle;

namespace CelesteVita.Fast
{
    public static class DecalFast
    {
        // Pixels of slack around the view, far more than any float rounding.
        const float Margin = 16f;
        static Type plainImage;
        public static int Culled, Drawn;   // diagnostics

        public static void Render(Decal self)
        {
            Vector2 position = self.Position;
            if (self.parallax)
            {
                Vector2 vector = (self.Scene as Level).Camera.Position + new Vector2(160f, 90f);
                Vector2 vector2 = (self.Position - vector) * self.parallaxAmount;
                self.Position += vector2;
            }
            if (self.wave != null)
                self.Position.Y += self.wave.Value * 4f;
            if (!OffScreen(self))
                self.Components.Render();   // Entity.Render
            self.Position = position;
        }

        static bool OffScreen(Decal self)
        {
            Level level = self.Scene as Level;
            if (level == null)
                return false;
            float left, right, top, bottom;
            if (!ViewBounds.Get(level.Camera, out left, out right, out top, out bottom))
                return false;
            if (plainImage == null)
                plainImage = typeof(Decal).GetNestedType("DecalImage", System.Reflection.BindingFlags.NonPublic);
            // Exactly one visible component, the plain image, and nothing else.
            List<Component> components = self.Components.components;
            Component visible = null;
            for (int i = 0; i < components.Count; i++)
            {
                Component c = components[i];
                if (!c.Visible)
                    continue;
                if (visible != null || c.GetType() != plainImage)
                    return false;
                visible = c;
            }
            if (visible == null)
                return false;
            List<MTexture> textures = self.textures;
            int index = (int) self.frame;
            if (index < 0 || index >= textures.Count)
                return false;   // let the game's own code meet the same index
            MTexture texture = textures[index];
            // DrawCentered(position, White, scale): the source rectangle placed with
            // origin Center - DrawOffset, scaled.
            Vector2 scale = self.scale;
            Vector2 origin = texture.Center - texture.DrawOffset;
            float x0 = self.Position.X - scale.X * origin.X, x1 = x0 + scale.X * texture.ClipRect.Width;
            float y0 = self.Position.Y - scale.Y * origin.Y, y1 = y0 + scale.Y * texture.ClipRect.Height;
            if (x1 < x0) { float t = x0; x0 = x1; x1 = t; }
            if (y1 < y0) { float t = y0; y0 = y1; y1 = t; }
            bool off = x1 < left - Margin || x0 > right + Margin ||
                       y1 < top - Margin || y0 > bottom + Margin;
            if (off) Culled++; else Drawn++;
            return off;
        }
    }
}
