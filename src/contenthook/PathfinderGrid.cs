// Rebuild the navigation grid from current tiles on every search. Hoist segment
// lookup out of the inner loop. Optional native search preserves the same sorted
// frontier; moving-solid handling and path reconstruction use the supplied IL.
using System;
using System.Collections;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.Linq.Expressions;
using System.Reflection;
using System.Reflection.Emit;
using System.Runtime.Serialization;
using System.Security.Cryptography;

namespace CelesteVita
{
    public static class PathfinderGrid
    {
        const BindingFlags All = BindingFlags.Public | BindingFlags.NonPublic |
                                 BindingFlags.Instance | BindingFlags.Static;
        static MethodInfo original;
        static DynamicMethod replacement;
        static Delegate root, initializeRoot, fallbackRoot, searchRoot;

        public delegate bool FindDelegate<TOwner, TVector>(TOwner owner, ref List<TVector> path,
            TVector from, TVector to, bool fewerTurns, bool logging);
        public delegate int SearchDelegate<TPoint, TTile>(List<TPoint> active, TPoint point,
            IComparer<TPoint> comparer, ref TTile first, int stride);

        static string Hash(MethodInfo method)
        {
            using (var sha = SHA256.Create())
                return BitConverter.ToString(sha.ComputeHash(method.GetMethodBody().GetILAsByteArray()))
                    .Replace("-", "").ToLowerInvariant();
        }

        public static DynamicMethod Generate(MethodInfo source, bool nativeSearch = false,
            bool hoistOffset = false)
        {
            if (Hash(source) != "f1d1eec00a9e2aa8bc26e3162e11b77d5b861fe851e2bb40edafb1906123f8c3")
                throw new NotSupportedException("Unrecognized pathfinder");
            Type owner = source.DeclaringType;
            FieldInfo mapField = owner.GetField("map", All);
            Type tile = mapField.FieldType.GetElementType();
            FieldInfo level = owner.GetField("level", All);
            FieldInfo solids = level.FieldType.GetField("SolidsData");
            Type point = source.GetMethodBody().LocalVariables[8].LocalType;
            FieldInfo comparer = owner.GetField("comparer", All);
            if (Hash(comparer.FieldType.GetMethod("Compare")) !=
                "ca3f87f8d808afb0e3de4e448e132f01fdeaa63b66163aef5114edeb468a8962")
                throw new NotSupportedException("Unrecognized path cost comparer");
            DynamicMethod search = GenerateSearch(owner, point, tile);
            searchRoot = search.CreateDelegate(typeof(SearchDelegate<,>).MakeGenericType(point, tile));
            DynamicMethod initialize = GenerateInitializer(owner, solids.FieldType, point);
            initializeRoot = initialize.CreateDelegate(Expression.GetFuncType(
                owner, typeof(int), typeof(int), point, typeof(bool)));
            DynamicMethod fallback = RuntimeIL.Rewrite(source, null, allowFinally: true);
            fallbackRoot = fallback.CreateDelegate(typeof(FindDelegate<,>).MakeGenericType(
                owner, source.GetParameters()[1].ParameterType));
            if (nativeSearch)
                PathfinderNative.Configure(owner);
            LocalBuilder firstCell = null, stride = null, cellX = null, cellY = null;
            LocalBuilder nativeResult = null, pathOffset = null, roomBounds = null;
            MethodInfo boundsGetter = level.FieldType.GetProperty("Bounds").GetGetMethod();
            bool emittedBounds = false;
            MethodInfo levelOffset = level.FieldType.GetProperty("LevelOffset").GetGetMethod();
            if (hoistOffset)
            {
                Assembly game = owner.Assembly;
                MethodInfo[] getters = {
                    levelOffset,
                    level.FieldType.GetProperty("Bounds").GetGetMethod(),
                    game.GetType("Celeste.Session").GetProperty("LevelData").GetGetMethod(),
                    game.GetType("Celeste.Session").GetProperty("MapData").GetGetMethod(),
                    game.GetType("Celeste.MapData").GetMethod("Get", new[] { typeof(string) })
                };
                string[] hashes = {
                    "7284d041bea9adb6fde0d2118a8178b5989b65edb1376a90671d32914865a9ca",
                    "2184736815381e8f9777c2ce9def7772614d2676cab437b1d31427798b50dd1e",
                    "ed27523a03aeb7991f34452c5a74e45317e9540924ae2295c4a3f9894dbe7c71",
                    "1733926ccceedb0093de771621e849e52bf386d81d54dbba3a1ac81234728584",
                    "cefcfadd8b7fa1c9c4bd5118ebf43dbb1b96876863ac6421fceccd951d3914c1"
                };
                for (int i = 0; i < getters.Length; i++)
                    if (Hash(getters[i]) != hashes[i])
                        throw new NotSupportedException("Unrecognized level offset dependency");
            }
            return RuntimeIL.Rewrite(source, delegate(MethodInfo call)
            {
                if (call == typeof(Math).GetMethod("Floor", new[] { typeof(double) }))
                    return typeof(SceneIntervals).GetMethod("Floor");
                if (call == typeof(Math).GetMethod("Ceiling", new[] { typeof(double) }))
                    return typeof(PathfinderGrid).GetMethod("Ceiling");
                return null;
            }, prefix: delegate(ILGenerator il)
            {
                firstCell = il.DeclareLocal(tile.MakeByRefType());
                stride = il.DeclareLocal(typeof(int));
                cellX = il.DeclareLocal(typeof(int));
                cellY = il.DeclareLocal(typeof(int));
                if (nativeSearch)
                    nativeResult = il.DeclareLocal(typeof(int));
                if (hoistOffset)
                {
                    pathOffset = il.DeclareLocal(levelOffset.ReturnType);
                    roomBounds = il.DeclareLocal(boundsGetter.ReturnType);
                }
            }, beforeInstruction: delegate(ILGenerator il, int at,
                Func<int, Label> label)
            {
                if (hoistOffset && at == 0x6d9)
                {
                    // Reconstruction does not invoke gameplay callbacks. Resolve
                    // the room offset once, instead of searching the room list
                    // twice for every waypoint in the same path.
                    il.Emit(OpCodes.Ldarg_0);
                    il.Emit(OpCodes.Ldfld, level);
                    il.Emit(OpCodes.Call, levelOffset);
                    il.Emit(OpCodes.Stloc, pathOffset);
                }
                if (nativeSearch && at == 0x394)
                {
                    // Cells and endpoints have already passed the original
                    // checks. Rejoin its reconstruction after the native search.
                    il.Emit(OpCodes.Ldarg_0);
                    il.Emit(OpCodes.Ldfld, mapField);
                    il.Emit(OpCodes.Ldsfld, owner.GetField("directions", All));
                    il.Emit(OpCodes.Ldloc_2);
                    il.Emit(OpCodes.Ldloc_3);
                    foreach (byte local in new byte[] { 4, 5 })
                    foreach (string coordinate in new[] { "X", "Y" })
                    {
                        il.Emit(OpCodes.Ldloc_S, local);
                        il.Emit(OpCodes.Ldfld, point.GetField(coordinate));
                    }
                    il.Emit(OpCodes.Ldarg_S, (byte) 4);
                    il.Emit(OpCodes.Call, typeof(PathfinderNative).GetMethod("Search"));
                    il.Emit(OpCodes.Stloc, nativeResult);
                    il.Emit(OpCodes.Ldloc, nativeResult);
                    il.Emit(OpCodes.Ldc_I4_0);
                    Label completed = il.DefineLabel();
                    il.Emit(OpCodes.Bge, completed);
                    // Allocation limits may leave partially visited cells.
                    // Restart the full original method so it rebuilds the grid.
                    for (int argument = 0; argument < 6; argument++)
                        il.Emit(OpCodes.Ldarg, (short) argument);
                    il.Emit(OpCodes.Call, fallback);
                    il.Emit(OpCodes.Ret);
                    il.MarkLabel(completed);
                    il.Emit(OpCodes.Ldloc, nativeResult);
                    il.Emit(OpCodes.Stloc_S, (byte) 6);
                    il.Emit(OpCodes.Br, label(0x6b5));
                }
                if (at != 0x68)
                    return;
                il.Emit(OpCodes.Ldarg_0);
                il.Emit(OpCodes.Ldfld, mapField);
                il.Emit(OpCodes.Ldloc_2);
                il.Emit(OpCodes.Ldloc_3);
                il.Emit(OpCodes.Call, typeof(PathfinderGrid).GetMethod("DirectAddressingSupported"));
                Label supported = il.DefineLabel();
                Label fallbackPath = il.DefineLabel();
                il.Emit(OpCodes.Brfalse, fallbackPath);
                il.Emit(OpCodes.Ldarg_0);
                il.Emit(OpCodes.Ldfld, comparer);
                il.Emit(OpCodes.Brfalse, fallbackPath);
                il.Emit(OpCodes.Ldarg_0);
                il.Emit(OpCodes.Ldfld, comparer);
                il.Emit(OpCodes.Call, typeof(object).GetMethod("GetType"));
                il.Emit(OpCodes.Ldtoken, comparer.FieldType);
                il.Emit(OpCodes.Call, typeof(Type).GetMethod("GetTypeFromHandle"));
                il.Emit(OpCodes.Bne_Un, fallbackPath);
                il.Emit(OpCodes.Ldarg_0);
                il.Emit(OpCodes.Ldfld, comparer);
                il.Emit(OpCodes.Ldfld, comparer.FieldType.GetField("map", All));
                il.Emit(OpCodes.Ldarg_0);
                il.Emit(OpCodes.Ldfld, mapField);
                il.Emit(OpCodes.Beq, supported);
                il.MarkLabel(fallbackPath);
                for (int argument = 0; argument < 6; argument++)
                    il.Emit(OpCodes.Ldarg, (short) argument);
                il.Emit(OpCodes.Call, fallback);
                il.Emit(OpCodes.Ret);
                il.MarkLabel(supported);
                il.Emit(OpCodes.Ldarg_0);
                il.Emit(OpCodes.Ldfld, mapField);
                il.Emit(OpCodes.Ldc_I4_0);
                il.Emit(OpCodes.Ldc_I4_0);
                il.Emit(OpCodes.Call, mapField.FieldType.GetMethod("Address"));
                il.Emit(OpCodes.Stloc, firstCell);
                il.Emit(OpCodes.Ldarg_0);
                il.Emit(OpCodes.Ldfld, mapField);
                il.Emit(OpCodes.Ldc_I4_1);
                il.Emit(OpCodes.Call, typeof(Array).GetMethod("GetLength"));
                il.Emit(OpCodes.Stloc, stride);
                il.Emit(OpCodes.Ldarg_0);
                il.Emit(OpCodes.Ldloc_2);
                il.Emit(OpCodes.Ldloc_3);
                il.Emit(OpCodes.Ldloc_S, (byte) 8);
                il.Emit(OpCodes.Call, initialize);
                il.Emit(OpCodes.Brtrue, label(0x100));
            }, allowFinally: true, emitInstruction: delegate(ILGenerator il, OpCode code, object operand)
            {
                MethodInfo call = operand as MethodInfo;
                if (hoistOffset && call == boundsGetter)
                {
                    // The query header reads Left, Top, Width and Height from
                    // the same room before any obstacle or search work runs.
                    if (!emittedBounds)
                    {
                        il.Emit(code, call);
                        il.Emit(OpCodes.Dup);
                        il.Emit(OpCodes.Stloc, roomBounds);
                        emittedBounds = true;
                    }
                    else
                    {
                        il.Emit(OpCodes.Pop);
                        il.Emit(OpCodes.Ldloc, roomBounds);
                    }
                    return true;
                }
                if (hoistOffset && call == levelOffset)
                {
                    il.Emit(OpCodes.Pop);
                    il.Emit(OpCodes.Ldloc, pathOffset);
                    return true;
                }
                if (call != null && call.Name == "BinarySearch" &&
                    call.DeclaringType == owner.GetField("active", All).FieldType)
                {
                    il.Emit(OpCodes.Ldloc, firstCell);
                    il.Emit(OpCodes.Ldloc, stride);
                    il.Emit(OpCodes.Call, search);
                    return true;
                }
                if (code != OpCodes.Call || call == null || call.Name != "Address" ||
                    call.DeclaringType != mapField.FieldType)
                    return false;
                il.Emit(OpCodes.Stloc, cellY);
                il.Emit(OpCodes.Stloc, cellX);
                il.Emit(OpCodes.Pop);
                // The checked source bounds every cell against room dimensions.
                // Reuse one managed array reference instead of invoking Mono's
                // rectangular-array address helper at each search-node access.
                il.Emit(OpCodes.Ldloc, firstCell);
                il.Emit(OpCodes.Ldloc, cellX);
                il.Emit(OpCodes.Ldloc, stride);
                il.Emit(OpCodes.Mul);
                il.Emit(OpCodes.Ldloc, cellY);
                il.Emit(OpCodes.Add);
                il.Emit(OpCodes.Sizeof, tile);
                il.Emit(OpCodes.Mul);
                il.Emit(OpCodes.Add);
                return true;
            });
        }

        static DynamicMethod GenerateSearch(Type owner, Type point, Type tile)
        {
            Type list = typeof(List<>).MakeGenericType(point);
            Type comparer = typeof(IComparer<>).MakeGenericType(point);
            FieldInfo items = list.GetField("_items", All);
            FieldInfo size = list.GetField("_size", All);
            if (items == null || size == null)
                throw new NotSupportedException("Unrecognized list storage");
            var method = new DynamicMethod("VitaPathfinderSearch", typeof(int),
                new[] { list, point, comparer, tile.MakeByRefType(), typeof(int) }, owner, true);
            ILGenerator il = method.GetILGenerator();
            LocalBuilder data = il.DeclareLocal(point.MakeArrayType());
            LocalBuilder low = il.DeclareLocal(typeof(int));
            LocalBuilder high = il.DeclareLocal(typeof(int));
            LocalBuilder middle = il.DeclareLocal(typeof(int));
            LocalBuilder targetCost = il.DeclareLocal(typeof(int));
            LocalBuilder order = il.DeclareLocal(typeof(int));
            LocalBuilder current = il.DeclareLocal(point.MakeByRefType());
            Label loop = il.DefineLabel();
            Label check = il.DefineLabel();
            Label different = il.DefineLabel();
            Label earlier = il.DefineLabel();

            Action<bool> cost = delegate(bool target)
            {
                il.Emit(OpCodes.Ldarg_3);
                if (target) il.Emit(OpCodes.Ldarga_S, (byte) 1);
                else il.Emit(OpCodes.Ldloc, current);
                il.Emit(OpCodes.Ldfld, point.GetField("X"));
                il.Emit(OpCodes.Ldarg_S, (byte) 4);
                il.Emit(OpCodes.Mul);
                if (target) il.Emit(OpCodes.Ldarga_S, (byte) 1);
                else il.Emit(OpCodes.Ldloc, current);
                il.Emit(OpCodes.Ldfld, point.GetField("Y"));
                il.Emit(OpCodes.Add);
                il.Emit(OpCodes.Sizeof, tile);
                il.Emit(OpCodes.Mul);
                il.Emit(OpCodes.Add);
                il.Emit(OpCodes.Ldfld, tile.GetField("Cost", All));
            };
            il.Emit(OpCodes.Ldarg_0);
            il.Emit(OpCodes.Ldfld, items);
            il.Emit(OpCodes.Stloc, data);
            il.Emit(OpCodes.Ldarg_0);
            il.Emit(OpCodes.Ldfld, size);
            il.Emit(OpCodes.Ldc_I4_1);
            il.Emit(OpCodes.Sub);
            il.Emit(OpCodes.Stloc, high);
            cost(true);
            il.Emit(OpCodes.Stloc, targetCost);
            il.Emit(OpCodes.Br, check);
            il.MarkLabel(loop);
            // Match List.BinarySearch's midpoint and equality choice exactly,
            // including the caller's descending cost order and duplicate nodes.
            il.Emit(OpCodes.Ldloc, low);
            il.Emit(OpCodes.Ldloc, high);
            il.Emit(OpCodes.Ldloc, low);
            il.Emit(OpCodes.Sub);
            il.Emit(OpCodes.Ldc_I4_1);
            il.Emit(OpCodes.Shr);
            il.Emit(OpCodes.Add);
            il.Emit(OpCodes.Stloc, middle);
            il.Emit(OpCodes.Ldloc, data);
            il.Emit(OpCodes.Ldloc, middle);
            il.Emit(OpCodes.Ldelema, point);
            il.Emit(OpCodes.Stloc, current);
            il.Emit(OpCodes.Ldloc, targetCost);
            cost(false);
            il.Emit(OpCodes.Sub);
            il.Emit(OpCodes.Stloc, order);
            il.Emit(OpCodes.Ldloc, order);
            il.Emit(OpCodes.Brtrue, different);
            il.Emit(OpCodes.Ldloc, middle);
            il.Emit(OpCodes.Ret);
            il.MarkLabel(different);
            il.Emit(OpCodes.Ldloc, order);
            il.Emit(OpCodes.Ldc_I4_0);
            il.Emit(OpCodes.Bgt, earlier);
            il.Emit(OpCodes.Ldloc, middle);
            il.Emit(OpCodes.Ldc_I4_1);
            il.Emit(OpCodes.Add);
            il.Emit(OpCodes.Stloc, low);
            il.Emit(OpCodes.Br, check);
            il.MarkLabel(earlier);
            il.Emit(OpCodes.Ldloc, middle);
            il.Emit(OpCodes.Ldc_I4_1);
            il.Emit(OpCodes.Sub);
            il.Emit(OpCodes.Stloc, high);
            il.MarkLabel(check);
            il.Emit(OpCodes.Ldloc, low);
            il.Emit(OpCodes.Ldloc, high);
            il.Emit(OpCodes.Ble, loop);
            il.Emit(OpCodes.Ldloc, low);
            il.Emit(OpCodes.Not);
            il.Emit(OpCodes.Ret);
            return method;
        }

        public static bool DirectAddressingSupported(Array map, int width, int height)
        {
            return map != null && width > 0 && height > 0 &&
                map.GetLowerBound(0) == 0 && map.GetLowerBound(1) == 0 &&
                width <= map.GetLength(0) && height <= map.GetLength(1);
        }

        public static double Ceiling(double value)
        {
            // Same small-coordinate shortcut as SceneIntervals.Floor, retaining
            // signed zero and the framework path for non-finite/large values.
            if (value != 0 && value >= int.MinValue && value < int.MaxValue)
            {
                int integer = (int) value;
                if (value > integer)
                    return (double) integer + 1;
                return integer == 0 ? value * 0.0 : integer;
            }
            return Math.Ceiling(value);
        }

        public static bool Supported(Array map, Array segments, int width, int height, int x, int y)
        {
            // Unusual dimensions/offsets retain the original checks and exceptions.
            return width >= 0 && height >= 0 && x >= 0 && y >= 0 &&
                width <= map.GetLength(0) && height <= map.GetLength(1) &&
                (long) x + width <= (long) segments.GetLength(0) * 50 &&
                (long) y + height <= (long) segments.GetLength(1) * 50;
        }

        public static DynamicMethod GenerateInitializer(Type owner, Type virtualMap, Type point)
        {
            FieldInfo mapField = owner.GetField("map", All);
            FieldInfo level = owner.GetField("level", All);
            FieldInfo solids = level.FieldType.GetField("SolidsData");
            FieldInfo segmentsField = virtualMap.GetField("segments", All);
            // GetSegment/EmptyValue alone are insufficient if an extended getter
            // changes tile semantics. Validate the supplied getter as well.
            if (Hash(virtualMap.GetProperty("Item").GetGetMethod()) !=
                "7ad897f6d176eb0f6215ccc993255549d05cbef6f1918ee745539aed4eac7ec3")
                throw new NotSupportedException("Unrecognized virtual tile map");

            Type tile = mapField.FieldType.GetElementType();
            var method = new DynamicMethod("VitaPathfinderGrid", typeof(bool),
                new[] { owner, typeof(int), typeof(int), point }, owner, true);
            ILGenerator il = method.GetILGenerator();
            LocalBuilder map = il.DeclareLocal(mapField.FieldType);
            LocalBuilder tiles = il.DeclareLocal(virtualMap);
            LocalBuilder segments = il.DeclareLocal(segmentsField.FieldType);
            LocalBuilder segment = il.DeclareLocal(typeof(char[,]));
            LocalBuilder cell = il.DeclareLocal(tile.MakeByRefType());
            LocalBuilder x = il.DeclareLocal(typeof(int));
            LocalBuilder y = il.DeclareLocal(typeof(int));
            LocalBuilder worldX = il.DeclareLocal(typeof(int));
            LocalBuilder segmentX = il.DeclareLocal(typeof(int));
            LocalBuilder segmentY = il.DeclareLocal(typeof(int));
            LocalBuilder localX = il.DeclareLocal(typeof(int));
            LocalBuilder localY = il.DeclareLocal(typeof(int));
            LocalBuilder offsetX = il.DeclareLocal(typeof(int));
            LocalBuilder offsetY = il.DeclareLocal(typeof(int));
            Label supported = il.DefineLabel();
            Label outer = il.DefineLabel();
            Label outerCheck = il.DefineLabel();
            Label chunk = il.DefineLabel();
            Label inner = il.DefineLabel();
            Label innerCheck = il.DefineLabel();
            Label nextX = il.DefineLabel();
            Label populated = il.DefineLabel();
            Label valueReady = il.DefineLabel();

            il.Emit(OpCodes.Ldarg_0);
            il.Emit(OpCodes.Ldfld, mapField);
            il.Emit(OpCodes.Stloc, map);
            il.Emit(OpCodes.Ldarg_0);
            il.Emit(OpCodes.Ldfld, level);
            il.Emit(OpCodes.Ldfld, solids);
            il.Emit(OpCodes.Stloc, tiles);
            il.Emit(OpCodes.Ldloc, tiles);
            il.Emit(OpCodes.Ldfld, segmentsField);
            il.Emit(OpCodes.Stloc, segments);
            il.Emit(OpCodes.Ldarga_S, (byte) 3);
            il.Emit(OpCodes.Ldfld, point.GetField("X"));
            il.Emit(OpCodes.Stloc, offsetX);
            il.Emit(OpCodes.Ldarga_S, (byte) 3);
            il.Emit(OpCodes.Ldfld, point.GetField("Y"));
            il.Emit(OpCodes.Stloc, offsetY);
            il.Emit(OpCodes.Ldloc, map);
            il.Emit(OpCodes.Ldloc, segments);
            il.Emit(OpCodes.Ldarg_1);
            il.Emit(OpCodes.Ldarg_2);
            il.Emit(OpCodes.Ldloc, offsetX);
            il.Emit(OpCodes.Ldloc, offsetY);
            il.Emit(OpCodes.Call, typeof(PathfinderGrid).GetMethod("Supported"));
            il.Emit(OpCodes.Brtrue, supported);
            il.Emit(OpCodes.Ldc_I4_0);
            il.Emit(OpCodes.Ret);
            il.MarkLabel(supported);
            il.Emit(OpCodes.Ldc_I4_0);
            il.Emit(OpCodes.Stloc, x);
            il.Emit(OpCodes.Br, outerCheck);

            il.MarkLabel(outer);
            il.Emit(OpCodes.Ldloc, offsetX);
            il.Emit(OpCodes.Ldloc, x);
            il.Emit(OpCodes.Add);
            il.Emit(OpCodes.Stloc, worldX);
            il.Emit(OpCodes.Ldloc, worldX);
            il.Emit(OpCodes.Ldc_I4, 50);
            il.Emit(OpCodes.Div);
            il.Emit(OpCodes.Stloc, segmentX);
            il.Emit(OpCodes.Ldloc, worldX);
            il.Emit(OpCodes.Ldc_I4, 50);
            il.Emit(OpCodes.Rem);
            il.Emit(OpCodes.Stloc, localX);
            il.Emit(OpCodes.Ldloc, offsetY);
            il.Emit(OpCodes.Ldc_I4, 50);
            il.Emit(OpCodes.Div);
            il.Emit(OpCodes.Stloc, segmentY);
            il.Emit(OpCodes.Ldloc, offsetY);
            il.Emit(OpCodes.Ldc_I4, 50);
            il.Emit(OpCodes.Rem);
            il.Emit(OpCodes.Stloc, localY);
            il.Emit(OpCodes.Ldc_I4_0);
            il.Emit(OpCodes.Stloc, y);
            il.Emit(OpCodes.Ldarg_2);
            il.Emit(OpCodes.Brfalse, nextX);
            il.Emit(OpCodes.Ldloc, map);
            il.Emit(OpCodes.Ldloc, x);
            il.Emit(OpCodes.Ldc_I4_0);
            il.Emit(OpCodes.Call, mapField.FieldType.GetMethod("Address"));
            il.Emit(OpCodes.Stloc, cell);

            il.MarkLabel(chunk);
            il.Emit(OpCodes.Ldloc, segments);
            il.Emit(OpCodes.Ldloc, segmentX);
            il.Emit(OpCodes.Ldloc, segmentY);
            il.Emit(OpCodes.Call, segmentsField.FieldType.GetMethod("Get"));
            il.Emit(OpCodes.Stloc, segment);
            il.Emit(OpCodes.Br, innerCheck);

            il.MarkLabel(inner);
            il.Emit(OpCodes.Ldloc, cell);
            il.Emit(OpCodes.Ldloc, segment);
            il.Emit(OpCodes.Brtrue, populated);
            il.Emit(OpCodes.Ldloc, tiles);
            il.Emit(OpCodes.Ldfld, virtualMap.GetField("EmptyValue"));
            il.Emit(OpCodes.Br, valueReady);
            il.MarkLabel(populated);
            il.Emit(OpCodes.Ldloc, segment);
            il.Emit(OpCodes.Ldloc, localX);
            il.Emit(OpCodes.Ldloc, localY);
            il.Emit(OpCodes.Call, typeof(char[,]).GetMethod("Get"));
            il.MarkLabel(valueReady);
            il.Emit(OpCodes.Ldc_I4, (int) '0');
            il.Emit(OpCodes.Ceq);
            il.Emit(OpCodes.Ldc_I4_0);
            il.Emit(OpCodes.Ceq);
            il.Emit(OpCodes.Stfld, tile.GetField("Solid", All));
            il.Emit(OpCodes.Ldloc, cell);
            il.Emit(OpCodes.Ldc_I4, int.MaxValue);
            il.Emit(OpCodes.Stfld, tile.GetField("Cost", All));
            il.Emit(OpCodes.Ldloc, cell);
            FieldInfo parent = tile.GetField("Parent", All);
            il.Emit(OpCodes.Ldflda, parent);
            il.Emit(OpCodes.Initobj, parent.FieldType);
            Increment(il, y);
            Increment(il, localY);
            il.Emit(OpCodes.Ldloc, y);
            il.Emit(OpCodes.Ldarg_2);
            il.Emit(OpCodes.Bge, nextX);
            // CLR rectangular arrays store their last dimension contiguously.
            // Advance a managed interior reference only within the checked row;
            // it remains visible to the GC and never points past the array.
            il.Emit(OpCodes.Ldloc, cell);
            il.Emit(OpCodes.Sizeof, tile);
            il.Emit(OpCodes.Add);
            il.Emit(OpCodes.Stloc, cell);
            il.MarkLabel(innerCheck);
            il.Emit(OpCodes.Ldloc, y);
            il.Emit(OpCodes.Ldarg_2);
            il.Emit(OpCodes.Bge, nextX);
            il.Emit(OpCodes.Ldloc, localY);
            il.Emit(OpCodes.Ldc_I4, 50);
            il.Emit(OpCodes.Blt, inner);
            il.Emit(OpCodes.Ldc_I4_0);
            il.Emit(OpCodes.Stloc, localY);
            Increment(il, segmentY);
            il.Emit(OpCodes.Br, chunk);

            il.MarkLabel(nextX);
            Increment(il, x);
            il.MarkLabel(outerCheck);
            il.Emit(OpCodes.Ldloc, x);
            il.Emit(OpCodes.Ldarg_1);
            il.Emit(OpCodes.Blt, outer);
            il.Emit(OpCodes.Ldc_I4_1);
            il.Emit(OpCodes.Ret);
            return method;
        }

        static void Increment(ILGenerator il, LocalBuilder value)
        {
            il.Emit(OpCodes.Ldloc, value);
            il.Emit(OpCodes.Ldc_I4_1);
            il.Emit(OpCodes.Add);
            il.Emit(OpCodes.Stloc, value);
        }

        public static IntPtr[] Build()
        {
            try
            {
                Type type = Assembly.Load("Celeste").GetType("Celeste.Pathfinder", true);
                original = type.GetMethod("Find");
                const string marker = "ux0:data/Celeste/pathfinder-grid.txt";
                string mode = System.IO.File.Exists(marker) ? System.IO.File.ReadAllText(marker).Trim() : "";
                bool hoistOffset = mode == "native-offset";
                bool native = mode == "native" || hoistOffset;
                try
                {
                    replacement = Generate(original, native, hoistOffset);
                }
                catch (Exception error)
                {
                    if (!native) throw;
                    Console.WriteLine("pathfinder-grid: native setup unavailable; using managed search: " + error);
                    replacement = Generate(original);
                    native = false;
                }
                Type vector = original.GetParameters()[1].ParameterType;
                root = replacement.CreateDelegate(typeof(FindDelegate<,>).MakeGenericType(type, vector));
                if (native)
                    Console.WriteLine("pathfinder-grid: native sorted-frontier search enabled");
                if (native && hoistOffset)
                    Console.WriteLine("pathfinder-grid: path reconstruction room offset hoisted");
                return new[] { original.MethodHandle.Value, replacement.MethodHandle.Value };
            }
            catch (Exception error)
            {
                Console.WriteLine("pathfinder-grid: setup failed; original retained: " + error);
                return new IntPtr[0];
            }
        }

        static void CheckInitializer()
        {
            Type owner = original.DeclaringType;
            FieldInfo mapField = owner.GetField("map", All);
            Type tile = mapField.FieldType.GetElementType();
            FieldInfo levelField = owner.GetField("level", All);
            FieldInfo solidsField = levelField.FieldType.GetField("SolidsData");
            Type point = original.GetMethodBody().LocalVariables[8].LocalType;
            foreach (int offset in new[] { 0, 47, 99 })
            foreach (char empty in new[] { '0', 'x' })
            {
                object instance = FormatterServices.GetUninitializedObject(owner);
                object level = FormatterServices.GetUninitializedObject(levelField.FieldType);
                GC.SuppressFinalize(level);
                object tiles = Activator.CreateInstance(solidsField.FieldType, 150, 150, empty);
                PropertyInfo item = solidsField.FieldType.GetProperty("Item");
                item.SetValue(tiles, 'e', new object[] { offset + 1, offset + 2 });
                item.SetValue(tiles, '0', new object[] { offset + 2, offset + 1 });
                Array map = Array.CreateInstance(tile, 9, 10);
                levelField.SetValue(instance, level);
                solidsField.SetValue(level, tiles);
                mapField.SetValue(instance, map);
                object origin = Activator.CreateInstance(point, offset, offset);
                if (!(bool) initializeRoot.DynamicInvoke(instance, 7, 8, origin))
                    throw new InvalidOperationException("Supported grid rejected");
                for (int x = 0; x < 9; x++)
                for (int y = 0; y < 10; y++)
                {
                    object cell = map.GetValue(x, y);
                    bool inside = x < 7 && y < 8;
                    bool expected = inside && (char) item.GetValue(tiles,
                        new object[] { offset + x, offset + y }) != '0';
                    if ((bool) tile.GetField("Solid", All).GetValue(cell) != expected ||
                        (int) tile.GetField("Cost", All).GetValue(cell) != (inside ? int.MaxValue : 0) ||
                        tile.GetField("Parent", All).GetValue(cell) != null)
                        throw new InvalidOperationException("Navigation grid changed");
                }
                if ((bool) initializeRoot.DynamicInvoke(instance, 10, 8, origin))
                    throw new InvalidOperationException("Oversized grid did not fall back");
            }
            GC.KeepAlive(root);
            GC.KeepAlive(initializeRoot);
            GC.KeepAlive(fallbackRoot);
            GC.KeepAlive(searchRoot);
        }

        // These checks exercise the generated grid reader on hardware. Full
        // original/replacement search equivalence is checked by the host suite.
        public static void VerifyReference() { CheckInitializer(); }
        public static void VerifyPatched() { CheckInitializer(); }

        public static void Benchmark(object level)
        {
            Assembly game = level.GetType().Assembly;
            object save = game.GetType("Celeste.SaveData").GetField("Instance", All).GetValue(null);
            if (save == null || !(bool) save.GetType().GetField("DebugMode").GetValue(save) ||
                (int) save.GetType().GetField("FileSlot").GetValue(save) != 4)
                throw new InvalidOperationException("Path benchmark requires the debug save");

            Type finder = game.GetType("Celeste.Pathfinder");
            MethodInfo find = finder.GetMethod("Find");
            Type vector = find.GetParameters()[1].ParameterType;
            Type signature = typeof(FindDelegate<,>).MakeGenericType(finder, vector);
            // Clone the owner's original IL before comparing it to the installed
            // entry. Neither finder belongs to a live Seeker or changes the Level.
            Delegate reference = RuntimeIL.Rewrite(find, null, allowFinally: true).CreateDelegate(signature);
            Delegate installed = Delegate.CreateDelegate(signature, find);
            object tracker = level.GetType().GetProperty("Tracker").GetValue(level, null);
            IDictionary tracked = (IDictionary) tracker.GetType().GetProperty("Entities").GetValue(tracker, null);
            IList seekers = (IList) tracked[game.GetType("Celeste.Seeker")];
            IList players = (IList) tracked[game.GetType("Celeste.Player")];
            if (seekers.Count == 0 || players.Count == 0)
                throw new InvalidOperationException("Path benchmark needs a player and Seekers");
            object target = players[0].GetType().GetProperty("Center").GetValue(players[0], null);
            float targetX = (float) vector.GetField("X").GetValue(target);
            float targetY = (float) vector.GetField("Y").GetValue(target) - 2f;
            object before = Activator.CreateInstance(finder, level);
            object after = Activator.CreateInstance(finder, level);
            IList expectedPath = (IList) Activator.CreateInstance(typeof(List<>).MakeGenericType(vector));
            IList actualPath = (IList) Activator.CreateInstance(typeof(List<>).MakeGenericType(vector));
            long referenceTicks = 0, installedTicks = 0;
            int successful = 0;
            long nativeBefore = PathfinderNative.Searches, fallbackBefore = PathfinderNative.Fallbacks;
            const int count = 128;
            for (int i = -8; i < count; i++)
            {
                int phase = Math.Max(i, 0);
                object seeker = seekers[phase % seekers.Count];
                object center = seeker.GetType().GetProperty("Center").GetValue(seeker, null);
                float x = (float) vector.GetField("X").GetValue(center);
                float y = (float) vector.GetField("Y").GetValue(center);
                object from = Activator.CreateInstance(vector, x + phase % 8, y);
                object to = Activator.CreateInstance(vector, targetX + phase % 16 * 2f, targetY);
                object[] expectedArgs = { before, expectedPath, from, to, true, false };
                object[] actualArgs = { after, actualPath, from, to, true, false };
                long first, second;
                bool expected, actual;
                // Alternate order so the second call does not always inherit
                // warmer tile data or the same scheduling bias.
                if ((phase & 1) == 0)
                {
                    expected = Measure(reference, expectedArgs, out first);
                    actual = Measure(installed, actualArgs, out second);
                }
                else
                {
                    actual = Measure(installed, actualArgs, out second);
                    expected = Measure(reference, expectedArgs, out first);
                }
                if (expected != actual || expectedPath.Count != actualPath.Count)
                    throw new InvalidOperationException("On-device path result changed");
                for (int point = 0; point < expectedPath.Count; point++)
                    if (!Equals(expectedPath[point], actualPath[point]))
                        throw new InvalidOperationException("On-device path waypoint changed");
                if (i < 0)
                    continue;
                referenceTicks += first;
                installedTicks += second;
                if (actual)
                    successful++;
            }
            double toMicroseconds = 1000000.0 / Stopwatch.Frequency / count;
            Console.WriteLine("[pathfinder-bench] comparisons=" + count + " successful=" + successful +
                " original-us=" + (referenceTicks * toMicroseconds).ToString("F1", CultureInfo.InvariantCulture) +
                " installed-us=" + (installedTicks * toMicroseconds).ToString("F1", CultureInfo.InvariantCulture) +
                " native-searches=" + (PathfinderNative.Searches - nativeBefore) +
                " native-fallbacks=" + (PathfinderNative.Fallbacks - fallbackBefore));
            GC.KeepAlive(reference);
            GC.KeepAlive(installed);
        }

        static bool Measure(Delegate method, object[] args, out long elapsed)
        {
            long start = Stopwatch.GetTimestamp();
            bool result = (bool) method.DynamicInvoke(args);
            elapsed = Stopwatch.GetTimestamp() - start;
            return result;
        }
    }
}
