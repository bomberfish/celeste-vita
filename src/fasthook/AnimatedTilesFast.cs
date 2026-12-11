// Celeste.AnimatedTiles.Update and RenderAt, reading the tile map's segments
// directly.
//
// Both walk every cell of the camera clip (about 44 x 27 cells) through
// VirtualMap's indexer, which the JIT compiles as shared generic code: about
// 0.4 us a cell, ~0.45 ms of every Summit simulation step for a handful of
// animated tiles. Here the same cells are visited in the same order (column by
// column, top to bottom), with each column's run through an empty 50x50
// segment skipped at once -- the indexer returns EmptyValue (null) for every
// cell of a missing segment, and a null cell does nothing. Tiles are advanced
// and drawn with the game's own expressions. A map whose EmptyValue is not
// null uses the game's loops. The installer guards the game bodies by IL hash.
using System;
using System.Collections.Generic;
using Celeste;
using Microsoft.Xna.Framework;
using Monocle;

namespace CelesteVita.Fast
{
    public static class AnimatedTilesFast
    {
        const int Segment = 50;   // VirtualMap<T>.SegmentSize

        public static void Update(AnimatedTiles self)
        {
            Rectangle clip = self.GetClippedRenderTiles(1);
            VirtualMap<List<AnimatedTiles.Tile>> tiles = self.tiles;
            if (tiles.EmptyValue != null)
            {
                UpdateGame(self);
                return;
            }
            List<AnimatedTiles.Tile>[,][,] segments = tiles.segments;
            int right = clip.Right, bottom = clip.Bottom;
            for (int i = clip.Left; i < right; i++)
            {
                int sx = i / Segment, x = i - sx * Segment;
                int j = clip.Top;
                while (j < bottom)
                {
                    int sy = j / Segment;
                    int end = Math.Min(bottom, (sy + 1) * Segment);
                    List<AnimatedTiles.Tile>[,] segment = segments[sx, sy];
                    if (segment != null)
                        for (; j < end; j++)
                        {
                            List<AnimatedTiles.Tile> list = segment[x, j - sy * Segment];
                            if (list != null)
                                for (int k = 0; k < list.Count; k++)
                                {
                                    AnimatedTilesBank.Animation animation = self.Bank.Animations[list[k].AnimationID];
                                    list[k].Frame += Engine.DeltaTime / animation.Delay;
                                }
                        }
                    j = end;
                }
            }
        }

        // The game's bodies, word for word (maps with a non-null EmptyValue, and
        // the installer's post-detour reference).
        public static void UpdateGame(AnimatedTiles self)
        {
            Rectangle clip = self.GetClippedRenderTiles(1);
            for (int i = clip.Left; i < clip.Right; i++)
                for (int j = clip.Top; j < clip.Bottom; j++)
                {
                    List<AnimatedTiles.Tile> list = self.tiles[i, j];
                    if (list != null)
                        for (int k = 0; k < list.Count; k++)
                        {
                            AnimatedTilesBank.Animation animation = self.Bank.Animations[list[k].AnimationID];
                            list[k].Frame += Engine.DeltaTime / animation.Delay;
                        }
                }
        }

        public static void RenderAt(AnimatedTiles self, Vector2 position)
        {
            Rectangle clip = self.GetClippedRenderTiles(1);
            Color color = self.Color * self.Alpha;
            VirtualMap<List<AnimatedTiles.Tile>> tiles = self.tiles;
            if (tiles.EmptyValue != null)
            {
                RenderAtGame(self, position);
                return;
            }
            List<AnimatedTiles.Tile>[,][,] segments = tiles.segments;
            int right = clip.Right, bottom = clip.Bottom;
            for (int i = clip.Left; i < right; i++)
            {
                int sx = i / Segment, x = i - sx * Segment;
                int j = clip.Top;
                while (j < bottom)
                {
                    int sy = j / Segment;
                    int end = Math.Min(bottom, (sy + 1) * Segment);
                    List<AnimatedTiles.Tile>[,] segment = segments[sx, sy];
                    if (segment != null)
                        for (; j < end; j++)
                            DrawCell(self, segment[x, j - sy * Segment], position, color, i, j);
                    j = end;
                }
            }
        }

        public static void RenderAtGame(AnimatedTiles self, Vector2 position)
        {
            Rectangle clip = self.GetClippedRenderTiles(1);
            Color color = self.Color * self.Alpha;
            for (int i = clip.Left; i < clip.Right; i++)
                for (int j = clip.Top; j < clip.Bottom; j++)
                    DrawCell(self, self.tiles[i, j], position, color, i, j);
        }

        static void DrawCell(AnimatedTiles self, List<AnimatedTiles.Tile> list, Vector2 position, Color color, int i, int j)
        {
            if (list == null)
                return;
            for (int k = 0; k < list.Count; k++)
            {
                AnimatedTiles.Tile tile = list[k];
                AnimatedTilesBank.Animation animation = self.Bank.Animations[tile.AnimationID];
                animation.Frames[(int) tile.Frame % animation.Frames.Length].Draw(position + animation.Offset + new Vector2((float) i + 0.5f, (float) j + 0.5f) * 8f, animation.Origin, color, tile.Scale);
            }
        }
    }
}
