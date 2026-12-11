// Keep render-target identity across chapter loads and graphics resets.
// The supplied Reload method still creates the target; a scoped hint tells GXM
// which quality setting applies before it allocates the surface.
using System;
using System.Linq.Expressions;
using System.Reflection;
using System.Reflection.Emit;
using System.Runtime.InteropServices;
using System.Runtime.Serialization;

namespace CelesteVita
{
    public static class TargetNames
    {
        const BindingFlags All = BindingFlags.Public | BindingFlags.NonPublic |
                                 BindingFlags.Instance | BindingFlags.Static;
        static MethodInfo original;
        static DynamicMethod copy, replacement;
        static Delegate root;
        static bool verifying;
        static int verifiedEntries;

        [DllImport("__Internal", EntryPoint = "GXM_SetTargetRole")]
        static extern int NativeSetRole(int role);

        // Indirection is only used when allocating a target, and permits host
        // checks of nesting, exceptions and reloads without a graphics device.
        public static Func<int, int> SetRole = NativeSetRole;

        public static int Classify(string name, int width, int height)
        {
            if (width == 1024 && height == 1024 && name == "gameplay-buffer-5")
                return 7;
            if (width == 320 && height == 180)
            {
                switch (name)
                {
                    case "gameplay-buffer-0": return 2;
                    case "gameplay-buffer-1": return 3;
                    case "gameplay-buffer-2": return 4;
                    case "gameplay-buffer-3": return 5;
                    case "gameplay-buffer-4": return 6;
                    case "gameplay-buffer-10": return 8;
                    case "gameplay-buffer-11": return 9;
                }
            }
            return 1; // An explicitly named, unscaled target (including backdrops).
        }

        public static int Enter(string name, int width, int height)
        {
            return SetRole(Classify(name, width, height));
        }

        public static void Exit(int previous)
        {
            SetRole(previous);
        }

        public static bool VerifyEntry()
        {
            if (!verifying)
                return false;
            verifiedEntries++;
            return true;
        }

        public static DynamicMethod Generate(MethodInfo source)
        {
            if (source.Name != "Reload" || source.IsStatic || source.ReturnType != typeof(void) ||
                source.GetParameters().Length != 0)
                throw new NotSupportedException("Unexpected render-target Reload signature");
            Type type = source.DeclaringType;
            copy = RuntimeIL.Rewrite(source, null);
            var wrapper = new DynamicMethod("VitaNamedTargetReload", typeof(void),
                                            new[] { type }, type, true);
            ILGenerator il = wrapper.GetILGenerator();
            LocalBuilder previous = il.DeclareLocal(typeof(int));
            Label reload = il.DefineLabel();
            il.Emit(OpCodes.Call, typeof(TargetNames).GetMethod("VerifyEntry"));
            il.Emit(OpCodes.Brfalse, reload);
            il.Emit(OpCodes.Ret);
            il.MarkLabel(reload);
            foreach (string property in new[] { "Name", "Width", "Height" })
            {
                il.Emit(OpCodes.Ldarg_0);
                il.Emit(OpCodes.Call, type.GetProperty(property, All).GetGetMethod(true));
            }
            il.Emit(OpCodes.Call, typeof(TargetNames).GetMethod("Enter"));
            il.Emit(OpCodes.Stloc, previous);
            il.BeginExceptionBlock();
            il.Emit(OpCodes.Ldarg_0);
            il.Emit(OpCodes.Call, copy);
            il.BeginFinallyBlock();
            il.Emit(OpCodes.Ldloc, previous);
            il.Emit(OpCodes.Call, typeof(TargetNames).GetMethod("Exit"));
            il.EndExceptionBlock();
            il.Emit(OpCodes.Ret);
            return wrapper;
        }

        public static IntPtr[] Build()
        {
            try
            {
                Type type = Assembly.Load("Celeste").GetType("Monocle.VirtualRenderTarget", true);
                original = type.GetMethod("Reload", All | BindingFlags.DeclaredOnly);
                replacement = Generate(original);
                root = replacement.CreateDelegate(Expression.GetActionType(type));
                return new[] { original.MethodHandle.Value, replacement.MethodHandle.Value };
            }
            catch (Exception error)
            {
                Console.WriteLine("rt-names: setup failed; original retained: " + error);
                return new IntPtr[0];
            }
        }

        static void Verify(bool patched)
        {
            object value = FormatterServices.GetUninitializedObject(original.DeclaringType);
            GC.SuppressFinalize(value);
            verifiedEntries = 0;
            verifying = true;
            try
            {
                if (patched) original.Invoke(value, null);
                else root.DynamicInvoke(value);
                if (verifiedEntries != 1)
                    throw new InvalidOperationException("Reload did not enter the target-name scope");
            }
            finally { verifying = false; }
            GC.KeepAlive(copy);
            GC.KeepAlive(root);
        }

        public static void VerifyReference() { Verify(false); }
        public static void VerifyPatched() { Verify(true); }
    }
}
