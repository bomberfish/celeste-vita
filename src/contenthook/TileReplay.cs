// Replay unchanged TileGrid sprite data through FNA's existing deferred batch.
// Validate every visible cell and each distinct MTexture before reuse, including
// mutations through VirtualMap.GetSegment and MTexture.GetSubtexture(applyTo).
// The eight weakly keyed slots retain at most 2048 quads each (~1.6 MiB total).
// Keep their buffers across camera movement so scrolling does not churn the LOS.
using System;
using System.Collections.Generic;
using System.Reflection;
using System.Reflection.Emit;
using System.Linq.Expressions;
using System.Runtime.InteropServices;

namespace CelesteVita
{
    public static class TileReplay
    {
        const BindingFlags All = BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance | BindingFlags.Static;
        [StructLayout(LayoutKind.Explicit)] struct FloatInt
        { [FieldOffset(0)] public float F; [FieldOffset(0)] public int I; }
        public static int Bits(float value) { return new FloatInt { F = value }.I; }
        public class Header
        {
            public int Left, Top, Right, Bottom, Width, Height;
            public uint Color;
            public bool Enabled;
            public int X, Y;
            public bool Same(Header h)
            {
                return Left == h.Left && Top == h.Top && Right == h.Right && Bottom == h.Bottom
                    && Width == h.Width && Height == h.Height && Color == h.Color && X == h.X && Y == h.Y;
            }
        }
        public class Stamp
        {
            public object Tile, Texture;
            int x,y,w,h,ox,oy,tw,th;
            public bool Accept(object texture, int xx, int yy, int ww, int hh,
                float offsetX, float offsetY, int textureWidth, int textureHeight, bool check)
            {
                int bx=Bits(offsetX), by=Bits(offsetY);
                if (check) return Object.ReferenceEquals(texture,Texture) && x==xx && y==yy && w==ww && h==hh
                    && ox==bx && oy==by && tw==textureWidth && th==textureHeight;
                Texture=texture; x=xx; y=yy; w=ww; h=hh; ox=bx; oy=by; tw=textureWidth; th=textureHeight;
                return true;
            }
        }
        public class Entry
        {
            // Strong, not weak: every WeakReference.Target read or write is a
            // GCHandle icall, and Render compares up to eight entries per grid per
            // frame. The 8-slot ring evicts round-robin, so a previous level's
            // grids are released within a few frames of the level changing.
            public object Grid;
            public Header State = new Header();
            public object[] Cells;
            public Array Vertices, Textures;
            public Stamp[] Stamps;
            public int Count;
            public bool Valid;
        }
        public class BatchState
        { public Array Vertices, Textures; public int Count, Mode; public bool Begun; }
        static readonly Entry[] entries = new Entry[8];
        static int next;
        static bool disabled;
        static bool skipEmpty;
        static Header current = new Header();
        static readonly BatchState batchState = new BatchState();
        static Action<object,Header> readHeader;
        static Action<object,BatchState> readBatch;
        static Action<object,int> setCount;
        static Action<object,float,float> render;
        static Func<object,Stamp,bool,bool> textureCheck;
        static Func<Stamp[],bool> stampsMatch;
        static Func<object,Entry,bool,bool> scan;
        public static int Hits, Misses;

        public static void Render(object grid, float x, float y, object batch)
        {
            if (disabled)
            {
                render(grid, x, y);
                return;
            }
            readHeader(grid,current);
            if (!current.Enabled) return;
            // An empty camera clip produces no sprites. Do not let invisible
            // grids occupy cache slots or evict the grids still on screen.
            if (skipEmpty && (current.Right <= current.Left || current.Bottom <= current.Top))
                return;
            current.X=Bits(x); current.Y=Bits(y);
            readBatch(batch,batchState);
            long cells=(long)(current.Right-current.Left)*(current.Bottom-current.Top);
            if (batchState.Mode!=0 || !batchState.Begun || cells<0 || cells>8192
                || current.Right<current.Left || current.Bottom<current.Top)
            { render(grid,x,y); return; }
            Entry entry=null;
            for (int i=0;i<entries.Length;i++)
                if (entries[i]!=null && Object.ReferenceEquals(entries[i].Grid,grid)) { entry=entries[i]; break; }
            bool stable=entry!=null && current.Same(entry.State);
            if (entry!=null && entry.Valid && current.Same(entry.State)
                && batchState.Count<=batchState.Vertices.Length-entry.Count
                && batchState.Count<=batchState.Textures.Length-entry.Count)
            {
                bool same=true;
                if (stampsMatch != null)
                    same = stampsMatch(entry.Stamps);
                else
                    foreach (Stamp stamp in entry.Stamps)
                        if (!textureCheck(stamp.Tile,stamp,true)) { same=false; break; }
                if (same && scan(grid,entry,true))
                {
                    Array.Copy(entry.Vertices,0,batchState.Vertices,batchState.Count,entry.Count);
                    Array.Copy(entry.Textures,0,batchState.Textures,batchState.Count,entry.Count);
                    setCount(batch,batchState.Count+entry.Count);
                    Hits++;
                    return;
                }
            }
            Misses++;
            int start=batchState.Count;
            render(grid,x,y);
            readBatch(batch,batchState);
            int count=batchState.Count-start;
            if (count<0 || count>2048) return;
            // Rendering is already complete. Caching is optional, so a failed
            // snapshot must not turn a recoverable allocation into a game exit.
            try
            {
                if (entry == null)
                {
                    entry = entries[next];
                    if (entry == null)
                        entry = new Entry { Grid = grid };
                    else
                        entry.Grid = grid;
                    entries[next] = entry;
                    next = (next + 1) % entries.Length;
                }
                entry.Valid = false;
                Header old = entry.State;
                entry.State = current;
                current = old;

                // Wait for two matching headers, but retain the buffer capacity.
                // A one-tile camera scroll should not allocate new vertex arrays.
                if (!stable)
                    return;
                Capture(grid, entry, start, count, (int) cells);
            }
            catch (OutOfMemoryException)
            {
                Array.Clear(entries, 0, entries.Length);
                disabled = true;
                Console.WriteLine("tile-replay: cache released after memory pressure; using segment renderer");
            }
        }

        static void Capture(object grid, Entry entry, int start, int count, int cells)
        {
            if (entry.Cells == null || entry.Cells.Length < cells)
                entry.Cells = new object[cells];
            else
                Array.Clear(entry.Cells, cells, entry.Cells.Length - cells);
            scan(grid, entry, false);

            if (entry.Vertices == null || entry.Vertices.Length < count)
            {
                // Round growth up to reduce allocations as the visible tile count
                // changes. The admission check above caps this at 2048 quads.
                int capacity = 64;
                while (capacity < count)
                    capacity *= 2;
                entry.Vertices = Array.CreateInstance(
                    batchState.Vertices.GetType().GetElementType(), capacity);
                entry.Textures = Array.CreateInstance(
                    batchState.Textures.GetType().GetElementType(), capacity);
            }
            Array.Copy(batchState.Vertices, start, entry.Vertices, 0, count);
            Array.Copy(batchState.Textures, start, entry.Textures, 0, count);
            Array.Clear(entry.Textures, count, entry.Textures.Length - count);
            entry.Count = count;

            var distinct = new Dictionary<object, Stamp>();
            for (int i = 0; i < cells; i++)
            {
                object tile = entry.Cells[i];
                if (tile != null && !distinct.ContainsKey(tile))
                {
                    var stamp = new Stamp { Tile = tile };
                    textureCheck(tile, stamp, false);
                    distinct.Add(tile, stamp);
                }
            }
            entry.Stamps = new Stamp[distinct.Count];
            distinct.Values.CopyTo(entry.Stamps, 0);
            entry.Valid = true;
        }

        static MemberExpression F(Expression obj,string name) { return Expression.Field(obj,name); }
        static MemberExpression P(Expression obj,string name) { return Expression.Property(obj,name); }
        static UnaryExpression As(Expression obj,Type type) { return Expression.Convert(obj,type); }
        public static DynamicMethod Generate(MethodInfo original)
        {
            return Generate(original, false);
        }

        public static DynamicMethod Generate(MethodInfo original, bool fusedStamps, bool emptyClips = false)
        {
            skipEmpty = emptyClips;
            Type grid=original.DeclaringType, vector=original.GetParameters()[0].ParameterType;
            Type mt=grid.Assembly.GetType("Monocle.MTexture",true);
            stampsMatch = fusedStamps ? TileStampScan.Generate(mt) : null;
            Type batch=Assembly.Load("FNA").GetType("Microsoft.Xna.Framework.Graphics.SpriteBatch",true);
            var obj=Expression.Parameter(typeof(object),"obj");
            var header=Expression.Parameter(typeof(Header),"header");
            var g=As(obj,grid);
            MethodInfo getClip=grid.GetMethod("GetClippedRenderTiles");
            var clip=Expression.Variable(getClip.ReturnType,"clip");
            var body=new List<Expression>();
            body.Add(Expression.Assign(F(header,"Enabled"),Expression.Not(Expression.LessThanOrEqual(F(g,"Alpha"),Expression.Constant(0f)))));
            // GetClippedRenderTiles accesses Entity. Preserve Alpha's original early exit.
            var fill=new List<Expression>();
            fill.Add(Expression.Assign(clip,Expression.Call(g,getClip)));
            foreach(string edge in new[]{"Left","Top","Right","Bottom"}) fill.Add(Expression.Assign(F(header,edge),P(clip,edge)));
            fill.Add(Expression.Assign(F(header,"Width"),P(g,"TileWidth")));
            fill.Add(Expression.Assign(F(header,"Height"),P(g,"TileHeight")));
            Type color=grid.GetField("Color").FieldType;
            fill.Add(Expression.Assign(F(header,"Color"),P(Expression.Call(color.GetMethod("op_Multiply",new[]{color,typeof(float)}),F(g,"Color"),F(g,"Alpha")),"PackedValue")));
            fill.Add(Expression.Empty());
            body.Add(Expression.IfThen(F(header,"Enabled"),Expression.Block(fill)));
            readHeader=Expression.Lambda<Action<object,Header>>(Expression.Block(new[]{clip},body),obj,header).Compile();
            var state=Expression.Parameter(typeof(BatchState),"state"); var b=As(obj,batch);
            readBatch=Expression.Lambda<Action<object,BatchState>>(Expression.Block(
                Expression.Assign(F(state,"Vertices"),As(F(b,"vertexInfo"),typeof(Array))),
                Expression.Assign(F(state,"Textures"),As(F(b,"textureInfo"),typeof(Array))),
                Expression.Assign(F(state,"Count"),F(b,"numSprites")),
                Expression.Assign(F(state,"Mode"),As(F(b,"sortMode"),typeof(int))),
                Expression.Assign(F(state,"Begun"),F(b,"beginCalled")),Expression.Empty()),obj,state).Compile();
            var num=Expression.Parameter(typeof(int),"num");
            setCount=Expression.Lambda<Action<object,int>>(Expression.Block(Expression.Assign(F(b,"numSprites"),num),Expression.Empty()),obj,num).Compile();
            var stampParam=Expression.Parameter(typeof(Stamp),"stamp"); var check=Expression.Parameter(typeof(bool),"check");
            var m=As(obj,mt); var rect=Expression.Variable(mt.GetProperty("ClipRect").PropertyType,"rect");
            var texture=Expression.Variable(mt.GetProperty("Texture").PropertyType.GetField("Texture").FieldType,"texture");
            var offset=Expression.Variable(vector,"offset");
            textureCheck=Expression.Lambda<Func<object,Stamp,bool,bool>>(Expression.Block(new[]{rect,texture,offset},
                Expression.Assign(rect,P(m,"ClipRect")),Expression.Assign(texture,F(P(m,"Texture"),"Texture")),Expression.Assign(offset,P(m,"DrawOffset")),
                Expression.Call(stampParam,typeof(Stamp).GetMethod("Accept"),As(texture,typeof(object)),
                    F(rect,"X"),F(rect,"Y"),F(rect,"Width"),F(rect,"Height"),F(offset,"X"),F(offset,"Y"),P(texture,"Width"),P(texture,"Height"),check)),obj,stampParam,check).Compile();
            scan=GenerateScan(grid);
            DynamicMethod fallback=TileGridFast.Generate(original);
            var bridge=new DynamicMethod("VitaTileReplayFallback",typeof(void),new[]{typeof(object),typeof(float),typeof(float)},grid,true);
            ILGenerator il=bridge.GetILGenerator();
            il.Emit(OpCodes.Ldarg_0); il.Emit(OpCodes.Castclass,grid); il.Emit(OpCodes.Ldarg_1); il.Emit(OpCodes.Ldarg_2);
            il.Emit(OpCodes.Newobj,vector.GetConstructor(new[]{typeof(float),typeof(float)})); il.Emit(OpCodes.Call,fallback); il.Emit(OpCodes.Ret);
            render=(Action<object,float,float>)bridge.CreateDelegate(typeof(Action<object,float,float>));
            var wrapper=new DynamicMethod("VitaTileReplay",typeof(void),new[]{grid,vector},grid,true);
            il=wrapper.GetILGenerator(); il.Emit(OpCodes.Ldarg_0); il.Emit(OpCodes.Ldarg_1); il.Emit(OpCodes.Ldfld,vector.GetField("X"));
            il.Emit(OpCodes.Ldarg_1); il.Emit(OpCodes.Ldfld,vector.GetField("Y"));
            il.Emit(OpCodes.Call,grid.Assembly.GetType("Monocle.Draw").GetProperty("SpriteBatch").GetGetMethod());
            il.Emit(OpCodes.Call,typeof(TileReplay).GetMethod("Render")); il.Emit(OpCodes.Ret);
            wrapperRoot=wrapper.CreateDelegate(Expression.GetActionType(grid,vector));
            GC.KeepAlive(wrapperRoot);
            return wrapper;
        }
        static Delegate wrapperRoot;

        static Func<object,Entry,bool,bool> GenerateScan(Type grid)
        {
            // Use expression-tree typed array accesses; all map/texture types come
            // from the loaded game. Segment lookup is hoisted out of the inner loop.
            var obj=Expression.Parameter(typeof(object),"obj"); var entry=Expression.Parameter(typeof(Entry),"entry");
            var check=Expression.Parameter(typeof(bool),"check"); var g=As(obj,grid);
            Type mapType=grid.GetField("Tiles").FieldType;
            var map=Expression.Variable(mapType,"map");
            Type segmentsType=mapType.GetField("segments",All).FieldType;
            var segments=Expression.Variable(segmentsType,"segments");
            var segment=Expression.Variable(segmentsType.GetElementType(),"segment");
            var tile=Expression.Variable(segment.Type.GetElementType(),"tile");
            var x=Expression.Variable(typeof(int),"x"); var y=Expression.Variable(typeof(int),"y");
            var lx=Expression.Variable(typeof(int),"lx"); var oy=Expression.Variable(typeof(int),"oy");
            var end=Expression.Variable(typeof(int),"end"); var index=Expression.Variable(typeof(int),"index");
            var h=F(entry,"State"); var cells=F(entry,"Cells");
            var done=Expression.Label(typeof(bool)); var endX=Expression.Label(); var endGroup=Expression.Label(); var endRow=Expression.Label();
            var fifty=Expression.Constant(50);
            Expression cell=Expression.ArrayAccess(cells,index);
            var rows=Expression.Loop(Expression.Block(
                Expression.IfThen(Expression.GreaterThanOrEqual(y,end),Expression.Break(endRow)),
                Expression.Assign(tile,Expression.Condition(Expression.Equal(segment,Expression.Constant(null,segment.Type)),F(map,"EmptyValue"),Expression.ArrayAccess(segment,lx,Expression.Subtract(y,oy)))),
                Expression.IfThenElse(check,
                    Expression.IfThen(Expression.ReferenceNotEqual(cell,As(tile,typeof(object))),Expression.Return(done,Expression.Constant(false))),
                    Expression.Block(Expression.Assign(cell,As(tile,typeof(object))),Expression.Empty())),
                Expression.PostIncrementAssign(index),Expression.PostIncrementAssign(y)),endRow);
            var groups=Expression.Loop(Expression.Block(
                Expression.IfThen(Expression.GreaterThanOrEqual(y,F(h,"Bottom")),Expression.Break(endGroup)),
                Expression.Assign(oy,Expression.Multiply(Expression.Divide(y,fifty),fifty)),
                Expression.Assign(end,Expression.Call(typeof(Math).GetMethod("Min",new[]{typeof(int),typeof(int)}),Expression.Add(oy,fifty),F(h,"Bottom"))),
                Expression.Assign(segment,Expression.ArrayAccess(segments,Expression.Divide(x,fifty),Expression.Divide(y,fifty))),rows),endGroup);
            var columns=Expression.Loop(Expression.Block(
                Expression.IfThen(Expression.GreaterThanOrEqual(x,F(h,"Right")),Expression.Break(endX)),
                Expression.Assign(lx,Expression.Modulo(x,fifty)),Expression.Assign(y,F(h,"Top")),groups,Expression.PostIncrementAssign(x)),endX);
            return Expression.Lambda<Func<object,Entry,bool,bool>>(Expression.Block(
                new[]{map,segments,segment,tile,x,y,lx,oy,end,index},Expression.Assign(map,F(g,"Tiles")),Expression.Assign(segments,F(map,"segments")),
                Expression.Assign(x,F(h,"Left")),Expression.Assign(index,Expression.Constant(0)),columns,Expression.Label(done,Expression.Constant(true))),obj,entry,check).Compile();
        }
    }
}
