// FNA's two scaled SpriteBatch.Draw overloads, as ordinary compiled code.
//
// The arithmetic is FNA 21.03.05's Draw -> PushSprite -> GenerateVertexInfo in
// the same float operation order, so every vertex is bit-identical. What differs
// is the route: in Deferred mode the quad is written straight into the batch's
// vertex array, without the 16-argument PushSprite/GenerateVertexInfo calls,
// and rotation 0 or a quarter turn reuses sines and cosines computed once with
// the same Math.Sin/Math.Cos. Other sort modes, a full array, and source sizes
// that are not positive go through FNA's own code.
//
// This assembly is compiled against publicized copies of FNA.dll and
// Celeste.exe (tools/publicize) and LLVM AOT-compiled with them; the runtime
// skips access checks for it. See docs/llvm-aot.md, "Compiled hooks".
using System;
using System.Runtime.CompilerServices;
using Microsoft.Xna.Framework;
using Microsoft.Xna.Framework.Graphics;

namespace CelesteVita.Fast
{
    public static unsafe class SpriteBatchFast
    {
        // (float) Math.Sin/Cos of the float quarter turns, exactly as FNA
        // computes them for those arguments.
        static readonly float Angle1 = (float) Math.PI / 2f;
        static readonly float Angle2 = 2f * ((float) Math.PI / 2f);
        static readonly float Angle3 = 3f * ((float) Math.PI / 2f);
        static readonly float Sin2 = (float) Math.Sin(Angle2), Cos2 = (float) Math.Cos(Angle2);
        static readonly float Sin3 = (float) Math.Sin(Angle3), Cos3 = (float) Math.Cos(Angle3);
        static readonly float Sin1 = (float) Math.Sin(Angle1), Cos1 = (float) Math.Cos(Angle1);

        // 0, -0, or one of the float quarter turns Celeste's connectors use.
        public static bool IsQuarterTurn(float rotation)
        {
            return rotation == 0f || rotation == Angle1 || rotation == Angle2 || rotation == Angle3;
        }

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        static void SinCos(float rotation, out float sin, out float cos)
        {
            if (rotation == 0f)
            {
                sin = rotation;   // Math.Sin(+-0) is +-0
                cos = 1f;
            }
            else if (rotation == Angle1) { sin = Sin1; cos = Cos1; }
            else if (rotation == Angle2) { sin = Sin2; cos = Cos2; }
            else if (rotation == Angle3) { sin = Sin3; cos = Cos3; }
            else
            {
                sin = (float) Math.Sin(rotation);
                cos = (float) Math.Cos(rotation);
            }
        }

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        static float Extent(int size, float textureSize)
        {
            if (size > 0)
                return (float) size / textureSize;
            return Math.Sign(size) * Math.Max(Math.Abs(size), MathHelper.MachineEpsilonFloat) / textureSize;
        }

        public static void DrawVector(SpriteBatch self, Texture2D texture, Vector2 position,
            Rectangle? sourceRectangle, Color color, float rotation, Vector2 origin, Vector2 scale,
            SpriteEffects effects, float layerDepth)
        {
            self.CheckBegin("Draw");
            float tw = (float) texture.Width, th = (float) texture.Height;
            float sourceX, sourceY, sourceW, sourceH, destW, destH;
            if (sourceRectangle.HasValue)
            {
                Rectangle r = sourceRectangle.GetValueOrDefault();
                sourceX = r.X / tw;
                sourceY = r.Y / th;
                sourceW = Extent(r.Width, tw);
                sourceH = Extent(r.Height, th);
                destW = scale.X * r.Width;
                destH = scale.Y * r.Height;
            }
            else
            {
                sourceX = 0f; sourceY = 0f; sourceW = 1f; sourceH = 1f;
                destW = scale.X * texture.Width;
                destH = scale.Y * texture.Height;
            }
            float sin, cos;
            SinCos(rotation, out sin, out cos);
            Push(self, texture, sourceX, sourceY, sourceW, sourceH, position.X, position.Y, destW, destH,
                 color, origin.X / sourceW / tw, origin.Y / sourceH / th, sin, cos, layerDepth,
                 (byte) (effects & (SpriteEffects) 0x03));
        }

        // DrawVector for a caller drawing many sprites at one rotation: sin and cos
        // must be (float) Math.Sin(rotation) and (float) Math.Cos(rotation).
        public static void DrawVectorRotated(SpriteBatch self, Texture2D texture, Vector2 position,
            Rectangle sourceRectangle, Color color, float sin, float cos, Vector2 origin, Vector2 scale,
            SpriteEffects effects, float layerDepth)
        {
            self.CheckBegin("Draw");
            float tw = (float) texture.Width, th = (float) texture.Height;
            Rectangle r = sourceRectangle;
            float sourceX = r.X / tw, sourceY = r.Y / th;
            float sourceW = Extent(r.Width, tw), sourceH = Extent(r.Height, th);
            float destW = scale.X * r.Width, destH = scale.Y * r.Height;
            Push(self, texture, sourceX, sourceY, sourceW, sourceH, position.X, position.Y, destW, destH,
                 color, origin.X / sourceW / tw, origin.Y / sourceH / th, sin, cos, layerDepth,
                 (byte) (effects & (SpriteEffects) 0x03));
        }

        public static void SinCosOf(float rotation, out float sin, out float cos)
        {
            SinCos(rotation, out sin, out cos);
        }

        public static void DrawScalar(SpriteBatch self, Texture2D texture, Vector2 position,
            Rectangle? sourceRectangle, Color color, float rotation, Vector2 origin, float scale,
            SpriteEffects effects, float layerDepth)
        {
            self.CheckBegin("Draw");
            float tw = (float) texture.Width, th = (float) texture.Height;
            float sourceX, sourceY, sourceW, sourceH;
            float destW = scale, destH = scale;
            if (sourceRectangle.HasValue)
            {
                Rectangle r = sourceRectangle.GetValueOrDefault();
                sourceX = r.X / tw;
                sourceY = r.Y / th;
                sourceW = Extent(r.Width, tw);
                sourceH = Extent(r.Height, th);
                destW *= r.Width;
                destH *= r.Height;
            }
            else
            {
                sourceX = 0f; sourceY = 0f; sourceW = 1f; sourceH = 1f;
                destW *= texture.Width;
                destH *= texture.Height;
            }
            float sin, cos;
            if (rotation == 0f) { sin = rotation; cos = 1f; }
            else { sin = (float) Math.Sin(rotation); cos = (float) Math.Cos(rotation); }
            Push(self, texture, sourceX, sourceY, sourceW, sourceH, position.X, position.Y, destW, destH,
                 color, origin.X / sourceW / tw, origin.Y / sourceH / th, sin, cos, layerDepth,
                 (byte) (effects & (SpriteEffects) 0x03));
        }

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        static void Push(SpriteBatch self, Texture2D texture, float sourceX, float sourceY, float sourceW,
            float sourceH, float destinationX, float destinationY, float destinationW, float destinationH,
            Color color, float originX, float originY, float rotationSin, float rotationCos, float depth,
            byte effects)
        {
            int n = self.numSprites;
            SpriteBatch.VertexPositionColorTexture4[] vertices = self.vertexInfo;
            if (self.sortMode != SpriteSortMode.Deferred || n >= vertices.Length)
            {
                self.PushSprite(texture, sourceX, sourceY, sourceW, sourceH, destinationX, destinationY,
                    destinationW, destinationH, color, originX, originY, rotationSin, rotationCos, depth, effects);
                return;
            }
            fixed (SpriteBatch.VertexPositionColorTexture4* sprite = &vertices[n])
            {
                float cornerX = -originX * destinationW;
                float cornerY = -originY * destinationH;
                sprite->Position0.X = (-rotationSin * cornerY) + (rotationCos * cornerX) + destinationX;
                sprite->Position0.Y = (rotationCos * cornerY) + (rotationSin * cornerX) + destinationY;
                cornerX = (1.0f - originX) * destinationW;
                cornerY = -originY * destinationH;
                sprite->Position1.X = (-rotationSin * cornerY) + (rotationCos * cornerX) + destinationX;
                sprite->Position1.Y = (rotationCos * cornerY) + (rotationSin * cornerX) + destinationY;
                cornerX = -originX * destinationW;
                cornerY = (1.0f - originY) * destinationH;
                sprite->Position2.X = (-rotationSin * cornerY) + (rotationCos * cornerX) + destinationX;
                sprite->Position2.Y = (rotationCos * cornerY) + (rotationSin * cornerX) + destinationY;
                cornerX = (1.0f - originX) * destinationW;
                cornerY = (1.0f - originY) * destinationH;
                sprite->Position3.X = (-rotationSin * cornerY) + (rotationCos * cornerX) + destinationX;
                sprite->Position3.Y = (rotationCos * cornerY) + (rotationSin * cornerX) + destinationY;
                float[] flipX = SpriteBatch.CornerOffsetX, flipY = SpriteBatch.CornerOffsetY;
                sprite->TextureCoordinate0.X = (flipX[0 ^ effects] * sourceW) + sourceX;
                sprite->TextureCoordinate0.Y = (flipY[0 ^ effects] * sourceH) + sourceY;
                sprite->TextureCoordinate1.X = (flipX[1 ^ effects] * sourceW) + sourceX;
                sprite->TextureCoordinate1.Y = (flipY[1 ^ effects] * sourceH) + sourceY;
                sprite->TextureCoordinate2.X = (flipX[2 ^ effects] * sourceW) + sourceX;
                sprite->TextureCoordinate2.Y = (flipY[2 ^ effects] * sourceH) + sourceY;
                sprite->TextureCoordinate3.X = (flipX[3 ^ effects] * sourceW) + sourceX;
                sprite->TextureCoordinate3.Y = (flipY[3 ^ effects] * sourceH) + sourceY;
                sprite->Position0.Z = depth;
                sprite->Position1.Z = depth;
                sprite->Position2.Z = depth;
                sprite->Position3.Z = depth;
                sprite->Color0 = color;
                sprite->Color1 = color;
                sprite->Color2 = color;
                sprite->Color3 = color;
            }
            self.textureInfo[n] = texture;
            self.numSprites = n + 1;
        }
    }
}
