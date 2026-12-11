// Validate a cached grid's texture stamps in one typed loop. All properties are
// still read on every draw, including edits made directly through game objects.
using System;
using System.Linq.Expressions;
using System.Reflection;

namespace CelesteVita
{
    public static class TileStampScan
    {
        const BindingFlags All = BindingFlags.Public | BindingFlags.NonPublic |
                                 BindingFlags.Instance | BindingFlags.Static;

        static MemberExpression Field(Expression value, string name)
        {
            return Expression.Field(value, value.Type.GetField(name, All));
        }

        public static Func<TileReplay.Stamp[], bool> Generate(Type tileType)
        {
            var stamps = Expression.Parameter(typeof(TileReplay.Stamp[]), "stamps");
            var index = Expression.Variable(typeof(int), "index");
            var stamp = Expression.Variable(typeof(TileReplay.Stamp), "stamp");
            var tile = Expression.Variable(tileType, "tile");
            var rectangle = Expression.Variable(tileType.GetProperty("ClipRect").PropertyType, "rectangle");
            Type virtualTexture = tileType.GetProperty("Texture").PropertyType;
            var texture = Expression.Variable(virtualTexture.GetField("Texture").FieldType, "texture");
            var offset = Expression.Variable(tileType.GetProperty("DrawOffset").PropertyType, "offset");
            var width = Expression.Variable(typeof(int), "width");
            var height = Expression.Variable(typeof(int), "height");
            var done = Expression.Label(typeof(bool), "done");
            var end = Expression.Label("end");

            Expression same = Expression.ReferenceEqual(
                Expression.Convert(texture, typeof(object)), Field(stamp, "Texture"));
            foreach (string pair in new[] { "x:X", "y:Y", "w:Width", "h:Height" })
            {
                string[] names = pair.Split(':');
                same = Expression.AndAlso(same, Expression.Equal(
                    Field(stamp, names[0]), Field(rectangle, names[1])));
            }
            foreach (string pair in new[] { "ox:X", "oy:Y" })
            {
                string[] names = pair.Split(':');
                same = Expression.AndAlso(same, Expression.Equal(Field(stamp, names[0]),
                    Expression.Call(typeof(TileReplay).GetMethod("Bits"), Field(offset, names[1]))));
            }
            same = Expression.AndAlso(same, Expression.Equal(Field(stamp, "tw"), width));
            same = Expression.AndAlso(same, Expression.Equal(Field(stamp, "th"), height));

            // Read properties in the original order before comparing. A changed
            // stamp must not hide an exception from a later property getter.
            var body = Expression.Block(
                Expression.IfThen(Expression.GreaterThanOrEqual(index, Expression.ArrayLength(stamps)),
                    Expression.Break(end)),
                Expression.Assign(stamp, Expression.ArrayIndex(stamps, index)),
                Expression.Assign(tile, Expression.Convert(Field(stamp, "Tile"), tileType)),
                Expression.Assign(rectangle, Expression.Property(tile, "ClipRect")),
                Expression.Assign(texture, Field(Expression.Property(tile, "Texture"), "Texture")),
                Expression.Assign(offset, Expression.Property(tile, "DrawOffset")),
                Expression.Assign(width, Expression.Property(texture, "Width")),
                Expression.Assign(height, Expression.Property(texture, "Height")),
                Expression.IfThen(Expression.Not(same), Expression.Return(done, Expression.Constant(false))),
                Expression.PostIncrementAssign(index));

            return Expression.Lambda<Func<TileReplay.Stamp[], bool>>(Expression.Block(
                new[] { index, stamp, tile, rectangle, texture, offset, width, height },
                Expression.Assign(index, Expression.Constant(0)),
                Expression.Loop(body, end),
                Expression.Label(done, Expression.Constant(true))), stamps).Compile();
        }
    }
}
