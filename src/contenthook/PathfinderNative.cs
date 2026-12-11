// A single native call performs the search over pinned, reference-free cells.
// CLR-generated accessors discover the layout instead of assuming object offsets.
using System;
using System.Reflection;
using System.Reflection.Emit;
using System.Runtime.InteropServices;

namespace CelesteVita
{
    public static class PathfinderNative
    {
        const BindingFlags Fields = BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance;
#if PATHFINDER_HOST
        const string Library = "celeste-pathfinder";
#else
        const string Library = "__Internal";
#endif
        [StructLayout(LayoutKind.Sequential)]
        struct Layout
        {
            internal int TileSize, Solid, Cost, HasParent, ParentX, ParentY;
            internal int PointSize, PointX, PointY;
        }

        [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
        static extern int vita_pathfinder_abi();
        [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
        static extern int vita_pathfinder_search(IntPtr grid, IntPtr directions, ref Layout layout,
            int stride, int width, int height, int fromX, int fromY, int toX, int toY, int fewerTurns);

        static Layout layout;
        static Func<Array, IntPtr> gridPointer, directionPointer;
        public static long Searches, Fallbacks;

        static Func<Array, IntPtr> Address(Type array, params FieldInfo[] fields)
        {
            var method = new DynamicMethod("VitaPinnedGridAddress", typeof(IntPtr),
                new[] { typeof(Array) }, typeof(PathfinderNative), true);
            ILGenerator il = method.GetILGenerator();
            il.Emit(OpCodes.Ldarg_0);
            il.Emit(OpCodes.Castclass, array);
            il.Emit(OpCodes.Ldc_I4_0);
            if (array.GetArrayRank() == 1)
                il.Emit(OpCodes.Ldelema, array.GetElementType());
            else
            {
                il.Emit(OpCodes.Ldc_I4_0);
                il.Emit(OpCodes.Call, array.GetMethod("Address"));
            }
            foreach (FieldInfo field in fields)
                il.Emit(OpCodes.Ldflda, field);
            il.Emit(OpCodes.Conv_I);
            il.Emit(OpCodes.Ret);
            return (Func<Array, IntPtr>) method.CreateDelegate(typeof(Func<Array, IntPtr>));
        }

        static int Size(Type type)
        {
            var method = new DynamicMethod("VitaGridCellSize", typeof(int), Type.EmptyTypes,
                typeof(PathfinderNative), true);
            ILGenerator il = method.GetILGenerator();
            il.Emit(OpCodes.Sizeof, type);
            il.Emit(OpCodes.Ret);
            return ((Func<int>) method.CreateDelegate(typeof(Func<int>)))();
        }

        static int Offset(Array sample, Func<Array, IntPtr> start, params FieldInfo[] fields)
        {
            Func<Array, IntPtr> address = Address(sample.GetType(), fields);
            return checked((int) (address(sample).ToInt64() - start(sample).ToInt64()));
        }

        static void Fits(int offset, int bytes, int size)
        {
            if (offset < 0 || offset > size - bytes)
                throw new NotSupportedException("Unexpected grid field layout");
        }

        public static void Configure(Type owner)
        {
            if (vita_pathfinder_abi() != 1)
                throw new NotSupportedException("Native pathfinder ABI mismatch");
            Type grid = owner.GetField("map", Fields).FieldType;
            Type tile = grid.GetElementType();
            FieldInfo solid = tile.GetField("Solid", Fields);
            FieldInfo cost = tile.GetField("Cost", Fields);
            FieldInfo parent = tile.GetField("Parent", Fields);
            if (!tile.IsValueType || tile.GetFields(Fields).Length != 3 || solid.FieldType != typeof(bool) ||
                cost.FieldType != typeof(int) || !parent.FieldType.IsGenericType ||
                parent.FieldType.GetGenericTypeDefinition() != typeof(Nullable<>))
                throw new NotSupportedException("Expected reference-free grid cells");
            Type point = Nullable.GetUnderlyingType(parent.FieldType);
            FieldInfo x = point.GetField("X"), y = point.GetField("Y");
            if (point.GetFields(Fields).Length != 2 || x.FieldType != typeof(int) || y.FieldType != typeof(int))
                throw new NotSupportedException("Expected integer grid points");
            FieldInfo hasValue = null, value = null;
            foreach (FieldInfo field in parent.FieldType.GetFields(Fields))
            {
                if (field.FieldType == typeof(bool)) hasValue = field;
                if (field.FieldType == point) value = field;
            }
            if (hasValue == null || value == null)
                throw new NotSupportedException("Unexpected nullable point layout");
            Array gridSample = Array.CreateInstance(tile, 1, 1);
            Array pointSample = Array.CreateInstance(point, 1);
            gridPointer = Address(grid);
            directionPointer = Address(point.MakeArrayType());
            GCHandle gridPin = GCHandle.Alloc(gridSample, GCHandleType.Pinned);
            GCHandle pointPin = default(GCHandle);
            try
            {
                pointPin = GCHandle.Alloc(pointSample, GCHandleType.Pinned);
                layout = new Layout {
                    TileSize = Size(tile),
                    Solid = Offset(gridSample, gridPointer, solid),
                    Cost = Offset(gridSample, gridPointer, cost),
                    HasParent = Offset(gridSample, gridPointer, parent, hasValue),
                    ParentX = Offset(gridSample, gridPointer, parent, value, x),
                    ParentY = Offset(gridSample, gridPointer, parent, value, y),
                    PointSize = Size(point),
                    PointX = Offset(pointSample, directionPointer, x),
                    PointY = Offset(pointSample, directionPointer, y)
                };
                Fits(layout.Solid, 1, layout.TileSize);
                Fits(layout.Cost, 4, layout.TileSize);
                Fits(layout.HasParent, 1, layout.TileSize);
                Fits(layout.ParentX, 4, layout.TileSize);
                Fits(layout.ParentY, 4, layout.TileSize);
                Fits(layout.PointX, 4, layout.PointSize);
                Fits(layout.PointY, 4, layout.PointSize);
            }
            finally
            {
                if (pointPin.IsAllocated) pointPin.Free();
                gridPin.Free();
            }
        }

        public static int Search(Array grid, Array directions, int width, int height,
            int fromX, int fromY, int toX, int toY, bool fewerTurns)
        {
            if (directions == null || directions.Length < 4)
            {
                Fallbacks++;
                return -1;
            }
            GCHandle gridPin = GCHandle.Alloc(grid, GCHandleType.Pinned);
            GCHandle directionPin = default(GCHandle);
            try
            {
                directionPin = GCHandle.Alloc(directions, GCHandleType.Pinned);
                int result = vita_pathfinder_search(gridPointer(grid), directionPointer(directions), ref layout,
                    grid.GetLength(1), width, height, fromX, fromY, toX, toY, fewerTurns ? 1 : 0);
                Searches++;
                if (result < 0) Fallbacks++;
                return result;
            }
            finally
            {
                if (directionPin.IsAllocated) directionPin.Free();
                gridPin.Free();
            }
        }
    }
}
