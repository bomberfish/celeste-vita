// Monocle.TileGrid.Render, with grids whose camera clip is empty skipped.
//
// Render is RenderAt(Entity.Position + Position); RenderAt returns when Alpha
// is not positive and otherwise draws exactly the tiles inside
// GetClippedRenderTiles(). When that rectangle is empty nothing is drawn, but
// the port's tile-replay path still does its bookkeeping first -- in Farewell's
// final room 60 floating-block groups, most of them off screen, about 2 ms a
// frame. This computes the same rectangle with GetClippedRenderTiles' own
// arithmetic and returns when it is empty; otherwise it calls RenderAt as the
// game does. Grids with no clip camera (which RenderAt draws whole) draw only
// the tiles that can reach the current render target; see DrawVisible.
using System;
using Microsoft.Xna.Framework;
using Microsoft.Xna.Framework.Graphics;
using Monocle;

namespace CelesteVita.Fast
{
    public static class TileGridFast
    {
        public static void Render(TileGrid self)
        {
            Vector2 position = self.Entity.Position + self.Position;
            if (self.Alpha > 0f)
            {
                if (self.ClipCamera != null)
                {
                    if (Empty(self, position))
                        return;
                }
                else if (DrawVisible(self, position))
                    return;
            }
            self.RenderAt(position);
        }

        // Grids without a clip camera (floating blocks' autotiled grids) draw every
        // tile. Here only the tiles that can reach the render target are drawn, in
        // RenderAt's order and with its arguments: the view is the current viewport
        // mapped back through the batch's transform (scale and translation only;
        // anything else, or no device, keeps RenderAt). False = not handled.
        static bool DrawVisible(TileGrid self, Vector2 position)
        {
            SpriteBatch batch = Monocle.Draw.SpriteBatch;
            if (batch == null || batch.GraphicsDevice == null)
                return false;
            Matrix m = batch.transformMatrix;
            if (m.M12 != 0f || m.M21 != 0f || m.M11 <= 0f || m.M22 <= 0f || m.M14 != 0f || m.M24 != 0f || m.M44 != 1f)
                return false;
            Viewport viewport = batch.GraphicsDevice.Viewport;
            // World rectangle the viewport shows, widened by two tiles.
            float tw = self.TileWidth, th = self.TileHeight;
            // SpriteBatch projects transformed [0, Width] x [0, Height] onto the viewport.
            float left = (0f - m.M41) / m.M11 - 2 * tw, right = (viewport.Width - m.M41) / m.M11 + 2 * tw;
            float top = (0f - m.M42) / m.M22 - 2 * th, bottom = (viewport.Height - m.M42) / m.M22 + 2 * th;
            int tilesX = self.Tiles.Columns, tilesY = self.Tiles.Rows;
            int i0 = Clamp((int) Math.Floor((left - position.X) / tw), tilesX), i1 = Clamp((int) Math.Ceiling((right - position.X) / tw), tilesX);
            int j0 = Clamp((int) Math.Floor((top - position.Y) / th), tilesY), j1 = Clamp((int) Math.Ceiling((bottom - position.Y) / th), tilesY);
            if (i0 == 0 && j0 == 0 && i1 == tilesX && j1 == tilesY)
                return false;   // wholly visible: RenderAt (and its replay cache) as usual
            if (i1 <= i0 || j1 <= j0)
                return true;    // wholly outside: nothing would reach the target
            // RenderAt with Alpha > 0 and no clip camera: clip = the whole grid.
            Color color = self.Color * self.Alpha;
            VirtualMap<MTexture> tiles = self.Tiles;
            for (int i = i0; i < i1; i++)
                for (int j = j0; j < j1; j++)
                    tiles[i, j]?.Draw(position + new Vector2(i * self.TileWidth, j * self.TileHeight), Vector2.Zero, color);
            return true;
        }

        static int Clamp(int v, int max)
        {
            return v < 0 ? 0 : v > max ? max : v;
        }

        // GetClippedRenderTiles, reduced to "is it empty".
        static bool Empty(TileGrid self, Vector2 vector)
        {
            int tilesX = self.Tiles.Columns, tilesY = self.Tiles.Rows;
            int val, val2, val3, val4;
            Camera clipCamera = self.ClipCamera;
            if (clipCamera == null)
            {
                val = -self.VisualExtend;
                val2 = -self.VisualExtend;
                val3 = tilesX + self.VisualExtend;
                val4 = tilesY + self.VisualExtend;
            }
            else
            {
                float left, right, top, bottom;
                if (!ViewBounds.Get(clipCamera, out left, out right, out top, out bottom))
                {
                    left = clipCamera.Left; right = clipCamera.Right; top = clipCamera.Top; bottom = clipCamera.Bottom;
                }
                val = (int) Math.Max(0.0, Math.Floor((left - vector.X) / (float) self.TileWidth) - (double) self.VisualExtend);
                val2 = (int) Math.Max(0.0, Math.Floor((top - vector.Y) / (float) self.TileHeight) - (double) self.VisualExtend);
                val3 = (int) Math.Min(tilesX, Math.Ceiling((right - vector.X) / (float) self.TileWidth) + (double) self.VisualExtend);
                val4 = (int) Math.Min(tilesY, Math.Ceiling((bottom - vector.Y) / (float) self.TileHeight) + (double) self.VisualExtend);
            }
            val = Math.Max(val, 0);
            val2 = Math.Max(val2, 0);
            val3 = Math.Min(val3, tilesX);
            val4 = Math.Min(val4, tilesY);
            return val3 - val <= 0 || val4 - val2 <= 0;
        }
    }
}
