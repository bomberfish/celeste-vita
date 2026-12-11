// Keep every particle and all rendering semantics, but inspect Active before
// copying the large Particle struct. Most slots in the fixed-capacity systems
// are inactive. Active particles still render from a copy, like the original.
using System;
using System.Reflection;
using System.Reflection.Emit;
using System.Linq.Expressions;
using System.Runtime.InteropServices;
using System.Runtime.Serialization;

namespace CelesteVita
{
    public static class ParticleFast
    {
        const BindingFlags All=BindingFlags.Public|BindingFlags.NonPublic|BindingFlags.Instance|BindingFlags.Static;
        static MethodInfo source;
        static DynamicMethod replacement;
        static Delegate root;
        public static DynamicMethod Generate(MethodInfo original)
        {
            Type system=original.DeclaringType;
            FieldInfo particles=system.GetField("particles",All);
            Type particle=particles.FieldType.GetElementType();
            MethodInfo draw=particle.GetMethod("Render",Type.EmptyTypes);
            FieldInfo active=particle.GetField("Active");
            if(original.Name!="Render" || original.IsStatic || original.ReturnType!=typeof(void)
                || original.GetParameters().Length!=0 || !particle.IsValueType || active.FieldType!=typeof(bool))
                throw new InvalidOperationException("Unsupported ParticleSystem.Render shape");
            var method=new DynamicMethod("VitaParticleRender",typeof(void),new[]{system},system,true);
            ILGenerator il=method.GetILGenerator();
            LocalBuilder array=il.DeclareLocal(particles.FieldType), index=il.DeclareLocal(typeof(int)), copy=il.DeclareLocal(particle);
            Label loop=il.DefineLabel(),next=il.DefineLabel(),done=il.DefineLabel();
            il.Emit(OpCodes.Ldarg_0); il.Emit(OpCodes.Ldfld,particles); il.Emit(OpCodes.Stloc,array);
            il.MarkLabel(loop); il.Emit(OpCodes.Ldloc,index); il.Emit(OpCodes.Ldloc,array); il.Emit(OpCodes.Ldlen); il.Emit(OpCodes.Conv_I4); il.Emit(OpCodes.Bge,done);
            il.Emit(OpCodes.Ldloc,array); il.Emit(OpCodes.Ldloc,index); il.Emit(OpCodes.Ldelema,particle); il.Emit(OpCodes.Ldfld,active); il.Emit(OpCodes.Brfalse,next);
            il.Emit(OpCodes.Ldloc,array); il.Emit(OpCodes.Ldloc,index); il.Emit(OpCodes.Ldelem,particle); il.Emit(OpCodes.Stloc,copy);
            il.Emit(OpCodes.Ldloca,copy); il.Emit(OpCodes.Call,draw);
            il.MarkLabel(next); il.Emit(OpCodes.Ldloc,index); il.Emit(OpCodes.Ldc_I4_1); il.Emit(OpCodes.Add); il.Emit(OpCodes.Stloc,index); il.Emit(OpCodes.Br,loop);
            il.MarkLabel(done); il.Emit(OpCodes.Ret);
            root=method.CreateDelegate(Expression.GetActionType(system));
            return method;
        }
        public static IntPtr[] Build()
        {
            try {
                source=Assembly.Load("Celeste").GetType("Monocle.ParticleSystem",true).GetMethod("Render",Type.EmptyTypes);
                replacement=Generate(source); Verify(source,replacement,4);
                Console.WriteLine("particle-fast: reference particle systems passed");
                return new[]{source.MethodHandle.Value,replacement.MethodHandle.Value};
            } catch(Exception e) {
                Console.WriteLine("particle-fast: verification failed; original retained: " + e); return new IntPtr[0];
            }
        }
        public static void VerifyPatched() { Verify(source,replacement,4); GC.KeepAlive(root); }
        static object Blank(Type t) { object o=FormatterServices.GetUninitializedObject(t); GC.SuppressFinalize(o); return o; }
        static void Set(object o,string name,object value)
        { o.GetType().GetProperty(name,All).GetSetMethod(true).Invoke(o,new[]{value}); }
        static byte[] Bytes(Array a,int count)
        {
            byte[] result=new byte[count*96]; GCHandle pin=GCHandle.Alloc(a,GCHandleType.Pinned);
            try { Marshal.Copy(pin.AddrOfPinnedObject(),result,0,result.Length); } finally { pin.Free(); } return result;
        }
        public static void Verify(MethodInfo original,DynamicMethod emitted,int cases)
        {
            Assembly game=original.DeclaringType.Assembly,fna=Assembly.Load("FNA");
            Type system=original.DeclaringType, particle=game.GetType("Monocle.Particle"), vector=fna.GetType("Microsoft.Xna.Framework.Vector2");
            Type color=fna.GetType("Microsoft.Xna.Framework.Color"), rect=fna.GetType("Microsoft.Xna.Framework.Rectangle");
            Type batchType=fna.GetType("Microsoft.Xna.Framework.Graphics.SpriteBatch"),texType=fna.GetType("Microsoft.Xna.Framework.Graphics.Texture2D");
            object tex=Blank(texType); Set(tex,"Width",1024); Set(tex,"Height",512);
            object vt=Blank(game.GetType("Monocle.VirtualTexture")); vt.GetType().GetField("Texture").SetValue(vt,tex);
            object mt=Blank(game.GetType("Monocle.MTexture")); Set(mt,"Texture",vt);
            Set(mt,"ClipRect",Activator.CreateInstance(rect,new object[]{11,13,8,6})); Set(mt,"Center",Activator.CreateInstance(vector,new object[]{3.5f,2f}));
            FieldInfo vertices=batchType.GetField("vertexInfo",All), textures=batchType.GetField("textureInfo",All), num=batchType.GetField("numSprites",All);
            object a=Blank(batchType),b=Blank(batchType);
            foreach(object batch in new[]{a,b}) {
                vertices.SetValue(batch,Array.CreateInstance(vertices.FieldType.GetElementType(),2048));
                textures.SetValue(batch,Array.CreateInstance(texType,2048)); batchType.GetField("beginCalled",All).SetValue(batch,true);
            }
            PropertyInfo batchProperty=game.GetType("Monocle.Draw").GetProperty("SpriteBatch"); object prior=batchProperty.GetValue(null,null);
            try {
                for(int test=0;test<cases;test++) {
                    object ps=Blank(system); Array data=Array.CreateInstance(particle,test%4==3?0:127);
                    for(int i=0;i<data.Length;i++) {
                        object p=Activator.CreateInstance(particle); bool active=test%4==0?false:test%4==1?i%7==0:true;
                        particle.GetField("Active").SetValue(p,active);
                        // Inactive slots may contain unusable references: they must never render.
                        particle.GetField("Source").SetValue(p,active?mt:null);
                        particle.GetField("Position").SetValue(p,Activator.CreateInstance(vector,new object[]{i*1.75f-31.2f,-i*0.5f+26.8f}));
                        particle.GetField("Size").SetValue(p,0.3f+i*0.01f); particle.GetField("Rotation").SetValue(p,i%3==0?0f:i*0.13f);
                        object rgba=Activator.CreateInstance(color); color.GetProperty("PackedValue").SetValue(rgba,0x913ac9feu+(uint)i,null); particle.GetField("Color").SetValue(p,rgba);
                        if(i%3==0) { object track=Blank(game.GetType("Monocle.Entity")); track.GetType().GetField("Position").SetValue(track,Activator.CreateInstance(vector,new object[]{4.5f,-7.25f})); particle.GetField("Track").SetValue(p,track); }
                        data.SetValue(p,i);
                    }
                    system.GetField("particles",All).SetValue(ps,data); Array before=(Array)data.Clone();
                    num.SetValue(a,0); num.SetValue(b,0);
                    batchProperty.GetSetMethod(true).Invoke(null,new[]{a}); original.Invoke(ps,null);
                    batchProperty.GetSetMethod(true).Invoke(null,new[]{b}); emitted.Invoke(null,new[]{ps});
                    int count=(int)num.GetValue(a); if(count!=(int)num.GetValue(b)) throw new Exception("Particle count differs");
                    byte[] aa=Bytes((Array)vertices.GetValue(a),count),bb=Bytes((Array)vertices.GetValue(b),count);
                    for(int i=0;i<aa.Length;i++) if(aa[i]!=bb[i]) throw new Exception("Particle vertex differs");
                    for(int i=0;i<count;i++) if(((Array)textures.GetValue(a)).GetValue(i)!=((Array)textures.GetValue(b)).GetValue(i)) throw new Exception("Particle texture order differs");
                    for(int i=0;i<data.Length;i++) if(!data.GetValue(i).Equals(before.GetValue(i))) throw new Exception("Particle state was modified");
                }
            } finally { batchProperty.GetSetMethod(true).Invoke(null,new[]{prior}); }
        }
    }
}
