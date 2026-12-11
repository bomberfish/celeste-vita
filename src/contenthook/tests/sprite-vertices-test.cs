// Compare the native generator with the user's FNA at runtime, with no assembly
// reference in this test or in the port. Exercises actual reference behavior.
using System;
using System.Reflection;
using System.Runtime.InteropServices;

unsafe class SpriteVerticesTest
{
    [DllImport("sprite_vertices", EntryPoint="vita_sprite_vertices")]
    static extern void Generate(IntPtr p, float sx, float sy, float sw, float sh,
        float dx, float dy, float dw, float dh, uint color,
        float ox, float oy, float rs, float rc, float depth, byte effects);

    static int Main(string[] argv)
    {
        Assembly fna = Assembly.LoadFrom(argv[0]);
        Type batch = fna.GetType("Microsoft.Xna.Framework.Graphics.SpriteBatch", true);
        Type colorType = fna.GetType("Microsoft.Xna.Framework.Color", true);
        MethodInfo reference = batch.GetMethod("GenerateVertexInfo", BindingFlags.Static | BindingFlags.NonPublic);
        PropertyInfo packed = colorType.GetProperty("PackedValue");
        IntPtr a = Marshal.AllocHGlobal(104), b = Marshal.AllocHGlobal(104);
        Random rng = new Random(4860);
        try
        {
            for (int test = 0; test < 4096; test++)
            {
                float[] f = new float[13];
                for (int j = 0; j < f.Length; j++) f[j] = (float)(rng.NextDouble() * 4 - 2);
                f[4] *= 1920; f[5] *= 1080; f[6] *= 256; f[7] *= 256;
                float angle = (test % 4 == 0) ? 0 : f[10];
                f[10] = (float)Math.Sin(angle); f[11] = (float)Math.Cos(angle);
                if (test % 8 == 0) { f[8] = 0; f[9] = 0; }
                if (test % 16 == 0) { f[6] = 0; f[7] = 0; }
                uint bits = (uint)rng.Next() | (test % 2 == 0 ? 0x80000000u : 0);
                byte effects = (byte)(test % 4);
                object color = Activator.CreateInstance(colorType);
                packed.SetValue(color, bits, null);
                for (int j = 0; j < 104; j++) { Marshal.WriteByte(a,j,0xa5); Marshal.WriteByte(b,j,0xa5); }
                object[] args = new object[16];
                args[0] = new IntPtr(a.ToInt64()+4);
                for (int j=1;j<9;j++) args[j]=f[j-1];
                args[9]=color;
                for (int j=10;j<15;j++) args[j]=f[j-2];
                args[15]=effects;
                reference.Invoke(null,args);
                Generate(new IntPtr(b.ToInt64()+4), f[0],f[1],f[2],f[3],f[4],f[5],f[6],f[7],bits,
                    f[8],f[9],f[10],f[11],f[12],effects);
                for (int word=0;word<26;word++)
                {
                    int x=Marshal.ReadInt32(a,word*4), y=Marshal.ReadInt32(b,word*4);
                    if (word==0 || word==25 || (word-1)%6==3)
                    {
                        if (x!=y) throw new Exception("color/guard mismatch at case "+test+", word "+word);
                    }
                    else
                    {
                        float af=*(float*)&x, bf=*(float*)&y;
                        // Mono on the host can keep wider intermediates than the
                        // Vita's float32 JIT. Allow float rounding, not pixel drift.
                        if (Math.Abs(af-bf)>0.001f || float.IsNaN(af) || float.IsNaN(bf))
                            throw new Exception("vertex mismatch at case "+test+", word "+word+": "+af+" vs "+bf);
                    }
                }
            }
        }
        finally { Marshal.FreeHGlobal(a); Marshal.FreeHGlobal(b); }
        Console.WriteLine("PASS: 4096 FNA reference cases, all flips, rotation, negative sizes, colors and guards");
        return 0;
    }
}
