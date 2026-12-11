// The camera's view rectangle (Camera.Left/Right/Top/Bottom), recomputed only
// when the camera or its position, zoom, origin or viewport changes. The cull
// tests ask for it once per decal or barrier; the edge getters each go through
// the camera's inverse matrix.
using Microsoft.Xna.Framework;
using Microsoft.Xna.Framework.Graphics;
using Monocle;

namespace CelesteVita.Fast
{
    public static class ViewBounds
    {
        static Camera camera;
        static Vector2 position, origin, zoom;
        static Viewport viewport;
        static float left, right, top, bottom;

        // False for a rotated camera (its view is not an axis-aligned rectangle).
        public static bool Get(Camera c, out float l, out float r, out float t, out float b)
        {
            if (c.angle != 0f)
            {
                l = r = t = b = 0f;
                return false;
            }
            if ((object) c != (object) camera || c.position != position || c.zoom != zoom ||
                c.origin != origin || c.Viewport.Width != viewport.Width || c.Viewport.Height != viewport.Height ||
                c.Viewport.X != viewport.X || c.Viewport.Y != viewport.Y)
            {
                camera = c;
                position = c.position;
                zoom = c.zoom;
                origin = c.origin;
                viewport = c.Viewport;
                left = c.Left; right = c.Right; top = c.Top; bottom = c.Bottom;
            }
            l = left; r = right; t = top; b = bottom;
            return true;
        }
    }
}
