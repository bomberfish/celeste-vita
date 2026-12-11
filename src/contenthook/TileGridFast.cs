// Runtime-typed TileGrid renderer. Walk each VirtualMap segment once per visible
// column, skip empty segments, and hoist invariant properties/coordinates. Tile
// order, clipping, tint, and live map edits are preserved; nothing is cached
// between frames. Game/FNA types are resolved only through reflection.
using System;
using System.Reflection;
using System.Reflection.Emit;
using System.Runtime.InteropServices;
using System.Runtime.Serialization;
using System.Linq.Expressions;

namespace CelesteVita
{
    public static class TileGridFast
    {
        const BindingFlags All = BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance | BindingFlags.Static;
        static Delegate root;
        static MethodInfo source;
        static DynamicMethod replacement;
        static void A(ILGenerator il, int n) { il.Emit(OpCodes.Ldarg, (short)n); }
        static void L(ILGenerator il, LocalBuilder n) { il.Emit(OpCodes.Ldloc, n); }
        static void S(ILGenerator il, LocalBuilder n) { il.Emit(OpCodes.Stloc, n); }
        static void I(ILGenerator il, int n) { il.Emit(OpCodes.Ldc_I4, n); }
        static void Property(ILGenerator il, LocalBuilder obj, string name)
        { il.Emit(OpCodes.Ldloca, obj); il.Emit(OpCodes.Call, obj.LocalType.GetProperty(name).GetGetMethod()); }

        public static DynamicMethod Generate(MethodInfo original)
        {
            Type grid = original.DeclaringType, vector = original.GetParameters()[0].ParameterType;
            FieldInfo tilesField = grid.GetField("Tiles"), alpha = grid.GetField("Alpha"), tint = grid.GetField("Color");
            Type mapType = tilesField.FieldType, color = tint.FieldType;
            FieldInfo segmentsField = mapType.GetField("segments", All), empty = mapType.GetField("EmptyValue");
            Type segmentsType = segmentsField.FieldType, segmentType = segmentsType.GetElementType();
            Type texture = segmentType.GetElementType();
            MethodInfo clipped = grid.GetMethod("GetClippedRenderTiles"), draw = texture.GetMethod("Draw", new[] {vector,vector,color});
            if (original.Name != "RenderAt" || original.IsStatic || original.ReturnType != typeof(void) ||
                mapType.GetField("SegmentSize").GetRawConstantValue().ToString() != "50" || draw == null)
                throw new InvalidOperationException("Unsupported TileGrid/VirtualMap shape");
            DynamicMethod method = new DynamicMethod("VitaTileGridRenderAt", typeof(void), new[] {grid,vector}, grid, true);
            ILGenerator il = method.GetILGenerator();
            LocalBuilder clip = il.DeclareLocal(clipped.ReturnType), map = il.DeclareLocal(mapType);
            LocalBuilder segments = il.DeclareLocal(segmentsType), segment = il.DeclareLocal(segmentType), tile = il.DeclareLocal(texture);
            LocalBuilder rgba = il.DeclareLocal(color), zero = il.DeclareLocal(vector), baseX = il.DeclareLocal(typeof(float));
            LocalBuilder x=il.DeclareLocal(typeof(int)), y=il.DeclareLocal(typeof(int)), endX=il.DeclareLocal(typeof(int)), endY=il.DeclareLocal(typeof(int));
            LocalBuilder sx=il.DeclareLocal(typeof(int)), sy=il.DeclareLocal(typeof(int)), localX=il.DeclareLocal(typeof(int)), offsetY=il.DeclareLocal(typeof(int));
            LocalBuilder chunkEnd=il.DeclareLocal(typeof(int)), tw=il.DeclareLocal(typeof(int)), th=il.DeclareLocal(typeof(int));
            Label done=il.DefineLabel(), column=il.DefineLabel(), group=il.DefineLabel(), row=il.DefineLabel(), nextColumn=il.DefineLabel();
            Label hasSegment=il.DefineLabel(), haveTile=il.DefineLabel(), nextRow=il.DefineLabel();
            A(il,0); il.Emit(OpCodes.Ldfld,alpha); il.Emit(OpCodes.Ldc_R4,0f); il.Emit(OpCodes.Ble,done);
            A(il,0); il.Emit(OpCodes.Call,clipped); S(il,clip);
            A(il,0); il.Emit(OpCodes.Ldfld,tilesField); S(il,map);
            L(il,map); il.Emit(OpCodes.Ldfld,segmentsField); S(il,segments);
            A(il,0); il.Emit(OpCodes.Ldfld,tint); A(il,0); il.Emit(OpCodes.Ldfld,alpha);
            il.Emit(OpCodes.Call,color.GetMethod("op_Multiply",new[]{color,typeof(float)})); S(il,rgba);
            A(il,0); il.Emit(OpCodes.Call,grid.GetProperty("TileWidth").GetGetMethod()); S(il,tw);
            A(il,0); il.Emit(OpCodes.Call,grid.GetProperty("TileHeight").GetGetMethod()); S(il,th);
            il.Emit(OpCodes.Ldloca,zero); il.Emit(OpCodes.Initobj,vector);
            Property(il,clip,"Left"); S(il,x); Property(il,clip,"Right"); S(il,endX); Property(il,clip,"Bottom"); S(il,endY);
            il.MarkLabel(column); L(il,x); L(il,endX); il.Emit(OpCodes.Bge,done);
            L(il,x); I(il,50); il.Emit(OpCodes.Div); S(il,sx);
            L(il,x); L(il,sx); I(il,50); il.Emit(OpCodes.Mul); il.Emit(OpCodes.Sub); S(il,localX);
            A(il,1); il.Emit(OpCodes.Ldfld,vector.GetField("X")); L(il,x); L(il,tw); il.Emit(OpCodes.Mul); il.Emit(OpCodes.Conv_R4); il.Emit(OpCodes.Add); S(il,baseX);
            Property(il,clip,"Top"); S(il,y);
            il.MarkLabel(group); L(il,y); L(il,endY); il.Emit(OpCodes.Bge,nextColumn);
            L(il,y); I(il,50); il.Emit(OpCodes.Div); S(il,sy); L(il,sy); I(il,50); il.Emit(OpCodes.Mul); S(il,offsetY);
            L(il,offsetY); I(il,50); il.Emit(OpCodes.Add); L(il,endY); il.Emit(OpCodes.Call,typeof(Math).GetMethod("Min",new[]{typeof(int),typeof(int)})); S(il,chunkEnd);
            L(il,segments); L(il,sx); L(il,sy); il.Emit(OpCodes.Call,segmentsType.GetMethod("Get")); S(il,segment);
            L(il,segment); il.Emit(OpCodes.Brtrue,hasSegment);
            L(il,map); il.Emit(OpCodes.Ldfld,empty); S(il,tile); L(il,tile); il.Emit(OpCodes.Brtrue,row);
            L(il,chunkEnd); S(il,y); il.Emit(OpCodes.Br,group);
            il.MarkLabel(hasSegment); il.MarkLabel(row);
            L(il,segment); il.Emit(OpCodes.Brfalse,haveTile);
            L(il,segment); L(il,localX); L(il,y); L(il,offsetY); il.Emit(OpCodes.Sub); il.Emit(OpCodes.Call,segmentType.GetMethod("Get")); S(il,tile);
            il.MarkLabel(haveTile); L(il,tile); il.Emit(OpCodes.Brfalse,nextRow);
            L(il,tile); L(il,baseX); A(il,1); il.Emit(OpCodes.Ldfld,vector.GetField("Y"));
            L(il,y); L(il,th); il.Emit(OpCodes.Mul); il.Emit(OpCodes.Conv_R4); il.Emit(OpCodes.Add);
            il.Emit(OpCodes.Newobj,vector.GetConstructor(new[]{typeof(float),typeof(float)})); L(il,zero); L(il,rgba); il.Emit(OpCodes.Callvirt,draw);
            il.MarkLabel(nextRow); L(il,y); I(il,1); il.Emit(OpCodes.Add); S(il,y); L(il,y); L(il,chunkEnd); il.Emit(OpCodes.Blt,row); il.Emit(OpCodes.Br,group);
            il.MarkLabel(nextColumn); L(il,x); I(il,1); il.Emit(OpCodes.Add); S(il,x); il.Emit(OpCodes.Br,column);
            il.MarkLabel(done); il.Emit(OpCodes.Ret);
            root = method.CreateDelegate(Expression.GetActionType(grid,vector));
            return method;
        }

        public static IntPtr[] Build()
        {
            try {
                source = Assembly.Load("Celeste").GetType("Monocle.TileGrid",true).GetMethod("RenderAt");
                string mode = System.IO.File.ReadAllText("ux0:data/Celeste/tile-fast.txt").Trim();
                bool replay = mode == "replay" || mode == "stamps";
                bool emptyClips = replay && System.IO.File.Exists("ux0:data/Celeste/tile-empty.txt");
                replacement = replay ? TileReplay.Generate(source, mode == "stamps", emptyClips) : Generate(source);
                Verify(source,replacement,4);
                if (emptyClips)
                    Console.WriteLine("tile-empty: empty camera clips bypass the replay cache");
                Console.WriteLine("tile-fast: four reference grids passed");
                Console.WriteLine("tile-fast: mode=" + (replay ? mode : "segments"));
                return new[]{source.MethodHandle.Value,replacement.MethodHandle.Value};
            } catch (Exception e) {
                Console.WriteLine("tile-fast: verification failed; original retained: " + e);
                return new IntPtr[0];
            }
        }
        public static void VerifyPatched() { Verify(source,replacement,4); GC.KeepAlive(root); }
        static object Blank(Type type) { object o=FormatterServices.GetUninitializedObject(type); GC.SuppressFinalize(o); return o; }
        static void Set(object obj,string property,object value)
        {
            PropertyInfo p=obj.GetType().GetProperty(property,All);
            MethodInfo setter=p.DeclaringType.GetProperty(property,All).GetSetMethod(true);
            if(setter==null) throw new Exception("No setter for " + p.DeclaringType + "." + property);
            setter.Invoke(obj,new[]{value});
        }
        static byte[] Bytes(Array array,int count)
        {
            byte[] bytes = new byte[count * 96];
            GCHandle pin = GCHandle.Alloc(array,GCHandleType.Pinned);
            try { Marshal.Copy(pin.AddrOfPinnedObject(),bytes,0,bytes.Length); } finally { pin.Free(); }
            return bytes;
        }
        public static void Verify(MethodInfo original, DynamicMethod emitted,int cases)
        {
            Assembly game=original.DeclaringType.Assembly, fna=Assembly.Load("FNA");
            Type gridType=original.DeclaringType, vector=original.GetParameters()[0].ParameterType;
            Type batchType=fna.GetType("Microsoft.Xna.Framework.Graphics.SpriteBatch"), texType=fna.GetType("Microsoft.Xna.Framework.Graphics.Texture2D");
            Type color=fna.GetType("Microsoft.Xna.Framework.Color"), rect=fna.GetType("Microsoft.Xna.Framework.Rectangle");
            Type mtType=game.GetType("Monocle.MTexture"), vtType=game.GetType("Monocle.VirtualTexture");
            Type mapType=gridType.GetField("Tiles").FieldType, entityType=game.GetType("Monocle.Entity");
            PropertyInfo batchProperty=game.GetType("Monocle.Draw").GetProperty("SpriteBatch");
            object previousBatch=batchProperty.GetValue(null,null);
            object tex=Blank(texType); Set(tex,"Width",1009); Set(tex,"Height",509);
            object vt=Blank(vtType); vtType.GetField("Texture").SetValue(vt,tex);
            object tile=Blank(mtType); Set(tile,"Texture",vt);
            Set(tile,"ClipRect",Activator.CreateInstance(rect,new object[]{3,5,8,6}));
            Set(tile,"DrawOffset",Activator.CreateInstance(vector,new object[]{1.25f,-0.5f}));
            object a=Blank(batchType),b=Blank(batchType);
            FieldInfo vertices=batchType.GetField("vertexInfo",All), textures=batchType.GetField("textureInfo",All), num=batchType.GetField("numSprites",All);
            // The on-device startup check exercises the same boundaries with
            // smaller arrays. Keep exhaustive large-grid/capacity cases on the host.
            int capacity=cases<=4 ? 512 : 8192;
            foreach(object batch in new[]{a,b}) {
                vertices.SetValue(batch,Array.CreateInstance(vertices.FieldType.GetElementType(),capacity));
                textures.SetValue(batch,Array.CreateInstance(texType,capacity));
                batchType.GetField("beginCalled",All).SetValue(batch,true);
            }
            try {
                Random rng=new Random(4871);
                for(int test=0;test<cases;test++) {
                    object grid=Blank(gridType), entity=Blank(entityType);
                    Set(grid,"Entity",entity); Set(grid,"TileWidth",8); Set(grid,"TileHeight",7);
                    gridType.GetField("Alpha").SetValue(grid,test%8==6 ? float.NaN : test%8==7 ? -1f : test%4==2 ? 0f : test%4==1 ? 0.5f : 1f);
                    object tint=Activator.CreateInstance(color); color.GetProperty("PackedValue").SetValue(tint,0xaedc7f42u,null); gridType.GetField("Color").SetValue(grid,tint);
                    gridType.GetField("Position").SetValue(grid,Activator.CreateInstance(vector,new object[]{-12.25f,6.5f}));
                    object map=Activator.CreateInstance(mapType,new object[]{65,57,test%4==3 ? tile : null});
                    gridType.GetField("Tiles").SetValue(grid,map);
                    for(int k=0;k<100;k++) mapType.GetProperty("Item").SetValue(map,k%5==0 ? null : tile,new object[]{rng.Next(test%4==0 || test%4==3 ? 40 : 65),rng.Next(test%4==0 || test%4==3 ? 40 : 57)});
                    if(test%4==1 || (cases<=4 && test%4==3)) {
                        Type cameraType=game.GetType("Monocle.Camera"); object camera=Activator.CreateInstance(cameraType,new object[]{100,80});
                        Set(camera,"X",test % 8 == 5 ? 1000f : 381.5f); Set(camera,"Y",321.25f); gridType.GetField("ClipCamera").SetValue(grid,camera); gridType.GetField("VisualExtend").SetValue(grid,1);
                    }
                    object position=Activator.CreateInstance(vector,new object[]{-23.125f+test,7.25f-test});
                    for(int revision=0;revision<7;revision++) {
                        if(revision==2) mapType.GetProperty("Item").SetValue(map,tile,new object[]{51,51});
                        if(revision==3) Set(tile,"DrawOffset",Activator.CreateInstance(vector,new object[]{-2.25f,3.5f}));
                        if(revision==4) {
                            Set(tile,"ClipRect",Activator.CreateInstance(rect,new object[]{7,11,5,4}));
                            position=Activator.CreateInstance(vector,new object[]{17.5f+test,-12.75f-test});
                        }
                        if(revision==5) {
                            // GetSegment exposes a mutable array: edits bypass set_Item.
                            Array segment=(Array)mapType.GetMethod("GetSegment").Invoke(map,new object[]{0,0});
                            if(segment!=null) segment.SetValue(tile,2,3);
                            gridType.GetField("Alpha").SetValue(grid,0.75f);
                        }
                    for(int repeat=0;repeat<3;repeat++) {
                    int prefix=revision==6 ? capacity-4 : 0;
                    // Also exercise replay's capacity fallback and preserve sprites
                    // already queued by an earlier entity.
                    if(revision==6 && ((Array)vertices.GetValue(a)).Length!=((Array)vertices.GetValue(b)).Length)
                        throw new Exception("Batch capacity differs");
                    num.SetValue(a,prefix); num.SetValue(b,prefix);
                    batchProperty.GetSetMethod(true).Invoke(null,new[]{a}); original.Invoke(grid,new[]{position});
                    batchProperty.GetSetMethod(true).Invoke(null,new[]{b}); emitted.Invoke(null,new[]{grid,position});
                    int count=(int)num.GetValue(a); if(count!=(int)num.GetValue(b)) throw new Exception("Tile count differs in grid " + test);
                    byte[] aa=Bytes((Array)vertices.GetValue(a),count),bb=Bytes((Array)vertices.GetValue(b),count);
                    for(int k=0;k<aa.Length;k++) if(aa[k]!=bb[k]) throw new Exception("Tile vertex bytes differ in grid " + test + " at " + k);
                    for(int k=0;k<count;k++) if(((Array)textures.GetValue(a)).GetValue(k)!=((Array)textures.GetValue(b)).GetValue(k)) throw new Exception("Tile texture order differs");
                    }
                    }
                }
            } finally { batchProperty.GetSetMethod(true).Invoke(null,new[]{previousBatch}); }
        }
    }
}
