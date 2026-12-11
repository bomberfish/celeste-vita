// Crystal connector artwork survives camera visits. Cull its offscreen images;
// render-only children can also omit their empty component updates.
using System;
using System.Collections.Generic;
using System.Linq.Expressions;
using System.Reflection;
using System.Reflection.Emit;
using System.Runtime.Serialization;

namespace CelesteVita
{
    // Identify connectors without keeping a registry of scene objects.
    public interface ICrystalFiller { }

    public static class CrystalFillers
    {
        const BindingFlags All = BindingFlags.Public | BindingFlags.NonPublic |
                                 BindingFlags.Instance | BindingFlags.Static;
        static Func<object, bool> outside;
        static Func<object, bool> captureGeometry;
        static MethodInfo original;
        static DynamicMethod replacement;
        static Delegate root, constructorRoot;
        static bool verifying;
        static bool idleChildren;
        static int verifiedEntries;

        public static bool Outside(object entity)
        {
            return entity is ICrystalFiller && outside != null && outside(entity);
        }

        public static bool OutsideKnown(object entity)
        {
            // Only the sealed connector's render override calls this path.
            return outside != null && outside(entity);
        }

        public static void RecordGeometry(object entity)
        {
            captureGeometry(entity);
        }

        static Expression Field(Expression value, string name)
        {
            return Expression.Field(value, value.Type.GetField(name, All));
        }

        static Expression PropertyField(Expression value, string name)
        {
            return Expression.Field(value, RuntimeShape.GetterField(
                value.Type.GetProperty(name, All).GetGetMethod(true)));
        }

        public static Func<object, bool> GenerateBounds(Assembly game, Type cacheType = null,
                                                        bool geometry = false, bool capture = false)
        {
            Type entityType = game.GetType("Monocle.Entity", true);
            Type levelType = game.GetType("Celeste.Level", true);
            Type imageType = game.GetType("Monocle.Image", true);
            Type textureType = game.GetType("Monocle.MTexture", true);
            RuntimeShape.RequireHash(imageType.GetMethod("Render"),
                "d9d6e1d5eeb9c10c03cb953e5433c165e1a8201a5740698c1909b1b6da3966a4");
            RuntimeShape.RequireHash(imageType.GetProperty("RenderPosition").GetGetMethod(),
                "3f3f5cace911c968bc7686c1034c6471d26ea5b0650405399c74e5fcf8a1e418");
            Type vectorType = imageType.GetField("Position").FieldType;
            RuntimeShape.RequireHash(textureType.GetMethod("Draw", new[] {
                vectorType, vectorType, imageType.GetField("Color").FieldType,
                vectorType, typeof(float), imageType.GetField("Effects").FieldType
            }), "aea131106c70d658533153afb4bdc73d034c2fcf5f407d90a15a5b0874a9cfc3");
            var input = Expression.Parameter(typeof(object), "entity");
            var entity = Expression.Variable(entityType, "entity");
            var level = Expression.Variable(levelType, "level");
            var image = Expression.Variable(imageType, "image");
            var texture = Expression.Variable(textureType, "texture");
            var camera = Expression.Variable(game.GetType("Monocle.Camera", true), "camera");
            var components = Expression.Variable(entityType.GetProperty("Components").PropertyType, "components");
            var list = Expression.Variable(components.Type.GetField("components", All).FieldType, "list");
            FieldInfo entries = list.Type.GetField("_items", All);
            if (list.Type.GetGenericTypeDefinition() != typeof(List<>) || entries == null ||
                entries.FieldType != game.GetType("Monocle.Component", true).MakeArrayType())
                throw new NotSupportedException("Unrecognized filler component storage");
            var index = Expression.Variable(typeof(int), "index");
            var radius = Expression.Variable(typeof(float), "radius");
            var envelope = Expression.Variable(typeof(float), "envelope");
            var validateTypes = Expression.Variable(typeof(bool), "validateTypes");
            var origin = Expression.Variable(typeof(float), "origin");
            var farEdge = Expression.Variable(typeof(float), "farEdge");
            var px = Expression.Variable(typeof(float), "x");
            var py = Expression.Variable(typeof(float), "y");
            var result = Expression.Label(typeof(bool));
            var end = Expression.Label();
            var body = new List<Expression>();
            Func<float, Expression> number = value => Expression.Constant(value);
            Func<Expression, Expression> missing = value => Expression.Equal(value,
                Expression.Constant(null, value.Type));
            Func<Expression, Expression> abs = value => Expression.Condition(
                Expression.LessThan(value, number(0)), Expression.Negate(value), value);
            Func<Expression, Expression> finite = value => Expression.AndAlso(
                Expression.GreaterThan(value, number(-10000000)),
                Expression.LessThan(value, number(10000000)));
            Func<Expression, Expression> reject = test => Expression.IfThen(test,
                Expression.Return(result, Expression.Constant(false)));
            Func<Expression, Expression, Expression, Expression> beyond = (x, y, extent) =>
                Expression.OrElse(Expression.OrElse(
                    Expression.LessThan(Expression.Add(x, extent),
                        Expression.Subtract(Field(Field(camera, "position"), "X"), number(16))),
                    Expression.GreaterThan(Expression.Subtract(x, extent),
                        Expression.Add(Field(Field(camera, "position"), "X"), number(336)))),
                    Expression.OrElse(
                        Expression.LessThan(Expression.Add(y, extent),
                            Expression.Subtract(Field(Field(camera, "position"), "Y"), number(16))),
                        Expression.GreaterThan(Expression.Subtract(y, extent),
                            Expression.Add(Field(Field(camera, "position"), "Y"), number(196)))));
            body.Add(Expression.Assign(entity, Expression.Convert(input, entityType)));
            Expression geometryReady = null, geometryRadius = null, geometryVersion = null;
            if (geometry)
            {
                Expression cached = Expression.Convert(input, cacheType);
                geometryReady = Field(cached, "GeometryReady");
                geometryRadius = Field(cached, "GeometryRadius");
                geometryVersion = Field(cached, "GeometryVersion");
            }
            if (capture)
                body.Add(Expression.Assign(geometryReady, Expression.Constant(false)));
            else
            {
                body.Add(Expression.Assign(level, Expression.TypeAs(PropertyField(entity, "Scene"), levelType)));
                body.Add(reject(missing(level)));
                body.Add(Expression.Assign(camera, Field(level, "Camera")));
                body.Add(reject(missing(camera)));
                body.Add(reject(Expression.NotEqual(Field(camera, "angle"), number(0))));
                foreach (string axis in new[] { "X", "Y" })
                {
                    body.Add(reject(Expression.NotEqual(Field(Field(camera, "zoom"), axis), number(1))));
                    body.Add(reject(Expression.NotEqual(Field(Field(camera, "origin"), axis), number(0))));
                    body.Add(reject(Expression.Not(finite(Field(Field(camera, "position"), axis)))));
                }
                foreach (string size in new[] { "Width", "Height" })
                    body.Add(reject(Expression.NotEqual(Expression.Property(Field(camera, "Viewport"), size),
                        Expression.Constant(size == "Width" ? 320 : 180))));
            }
            body.Add(Expression.Assign(components, PropertyField(entity, "Components")));
            // Rendering an unlocked, unchanged list has no lifecycle side effects.
            body.Add(reject(Expression.NotEqual(Expression.Convert(PropertyField(components, "LockMode"),
                typeof(int)), Expression.Constant(0))));
            foreach (string pending in new[] { "toAdd", "toRemove" })
                body.Add(reject(Expression.NotEqual(PropertyField(Field(components, pending), "Count"),
                    Expression.Constant(0))));
            body.Add(Expression.Assign(list, Field(components, "components")));
            if (geometry && !capture)
            {
                // AddSprite seals the private connector's local shape. Vanilla
                // only changes its world position and tint afterward; replacing
                // artwork creates a new child. List edits retain the live path.
                body.Add(Expression.IfThen(Expression.AndAlso(geometryReady,
                    Expression.Equal(geometryVersion, Field(list, "_version"))), Expression.Block(
                        Expression.Assign(px, Field(Field(entity, "Position"), "X")),
                        Expression.Assign(py, Field(Field(entity, "Position"), "Y")),
                        reject(Expression.Not(Expression.AndAlso(finite(px), finite(py)))),
                        Expression.Return(result, beyond(px, py, geometryRadius)))));
            }
            Expression checkedVersion = null, checkedTypes = null, listVersion = null;
            if (cacheType != null)
            {
                Expression cache = Expression.Convert(input, cacheType);
                checkedVersion = Field(cache, "CheckedVersion");
                checkedTypes = Field(cache, "CheckedTypes");
                listVersion = Field(list, "_version");
                body.Add(Expression.Assign(validateTypes, Expression.OrElse(
                    Expression.Not(checkedTypes), Expression.NotEqual(checkedVersion, listVersion))));
            }
            var loop = new List<Expression>();
            loop.Add(Expression.IfThen(Expression.GreaterThanOrEqual(index, PropertyField(list, "Count")),
                Expression.Break(end)));
            loop.Add(Expression.Assign(image, Expression.TypeAs(
                Expression.ArrayIndex(Expression.Field(list, entries), index), imageType)));
            Expression wrongType = Expression.Not(Expression.TypeEqual(image, imageType));
            loop.Add(reject(cacheType == null ? wrongType : Expression.AndAlso(validateTypes, wrongType)));
            loop.Add(reject(Expression.ReferenceNotEqual(PropertyField(image, "Entity"), entity)));
            loop.Add(Expression.Assign(texture, Field(image, "Texture")));
            loop.Add(reject(missing(texture)));
            Expression virtualTexture = PropertyField(texture, "Texture");
            loop.Add(reject(missing(virtualTexture)));
            loop.Add(reject(missing(Field(virtualTexture, "Texture"))));
            loop.Add(reject(Expression.Not(finite(Field(image, "Rotation")))));
            loop.Add(Expression.Assign(radius, number(0)));
            foreach (string axis in new[] { "X", "Y" })
            {
                Expression offset = Field(PropertyField(texture, "DrawOffset"), axis);
                Expression size = Expression.Convert(Field(PropertyField(texture, "ClipRect"),
                    axis == "X" ? "Width" : "Height"), typeof(float));
                Expression scale = Field(Field(image, "Scale"), axis);
                // The sum of both axis extents bounds any rotation. This avoids
                // trig while retaining resized or shaken image components.
                loop.Add(Expression.Assign(origin, Expression.Subtract(Field(Field(image, "Origin"), axis), offset)));
                loop.Add(Expression.Assign(farEdge, abs(Expression.Subtract(size, origin))));
                loop.Add(Expression.Assign(origin, abs(origin)));
                loop.Add(Expression.AddAssign(radius, Expression.Multiply(
                    Expression.Condition(Expression.GreaterThan(origin, farEdge), origin, farEdge), abs(scale))));
                Expression localPosition = Field(Field(image, "Position"), axis);
                loop.Add(Expression.Assign(axis == "X" ? px : py, capture ? localPosition :
                    Expression.Add(Field(Field(entity, "Position"), axis), localPosition)));
            }
            foreach (Expression value in new Expression[] { radius, px, py })
                loop.Add(reject(Expression.Not(finite(value))));
            if (capture)
            {
                foreach (Expression position in new Expression[] { px, py })
                {
                    Expression extent = Expression.Add(abs(position), radius);
                    loop.Add(Expression.IfThen(Expression.GreaterThan(extent, envelope),
                        Expression.Assign(envelope, extent)));
                }
            }
            else
                loop.Add(reject(Expression.Not(beyond(px, py, radius))));
            loop.Add(Expression.PostIncrementAssign(index));
            body.Add(Expression.Loop(Expression.Block(loop), end));
            if (cacheType != null)
            {
                // Component types cannot change in place. A list edit forces
                // validation again; transforms and ownership are always live.
                body.Add(Expression.Assign(checkedVersion, listVersion));
                body.Add(Expression.Assign(checkedTypes, Expression.Constant(true)));
            }
            if (capture)
            {
                body.Add(reject(Expression.Not(finite(envelope))));
                body.Add(Expression.Assign(geometryRadius, envelope));
                body.Add(Expression.Assign(geometryVersion, Field(list, "_version")));
                body.Add(Expression.Assign(geometryReady, Expression.Constant(true)));
            }
            body.Add(Expression.Label(result, Expression.Constant(true)));
            return Expression.Lambda<Func<object, bool>>(Expression.Block(
                new[] { entity, level, image, texture, camera, components, list, index, radius, envelope, validateTypes,
                    origin, farEdge, px, py }, body), input).Compile();
        }

        public static IntPtr[] Build()
        {
            try
            {
                Assembly game = Assembly.Load("Celeste");
                Type spinner = game.GetType("Celeste.CrystalStaticSpinner", true);
                Type entity = game.GetType("Monocle.Entity", true);
                original = spinner.GetMethod("AddSprite", All);
                RuntimeShape.RequireHash(original, "e4b254a6457c1393605745ff8e70a614d59a38d7f092e8e7003403aaa809fe26");
                bool geometry = System.IO.File.Exists("ux0:data/Celeste/crystal-geometry.txt");
                if (geometry)
                {
                    // These are every original path that can touch the private
                    // filler after construction. None changes its local shape.
                    RuntimeShape.RequireHash(spinner.GetMethod("Update", All),
                        "b8bf15600fe242083e3dedcd12e0f7cb082fe964f5c930e9dbcc993f66e8c362");
                    RuntimeShape.RequireHash(spinner.GetMethod("UpdateHue", All),
                        "e76cf1247906749f8b26e7ba7128c0ce5e4860a9e0bec797e534d8044608a290");
                    RuntimeShape.RequireHash(spinner.GetMethod("OnShake", All),
                        "c601e2702f9c056a1855316bdcad72a2dc739f49bed1ca6e25eb362538dec6e8");
                    RuntimeShape.RequireHash(spinner.GetMethod("ClearSprites", All),
                        "b2ef4cc428b1755c707bd67428ee54614440a97929d142f554db2deb60562255");
                    RuntimeShape.RequireHash(spinner.GetMethod("CreateSprites", All),
                        "31d8aa2e19b029ea99e03b142b5621d337be383ebd92159d42bbe00b2c5dab39");
                }
                Type vector = entity.GetField("Position").FieldType;
                ConstructorInfo constructor = entity.GetConstructor(new[] { vector });
                var assembly = AppDomain.CurrentDomain.DefineDynamicAssembly(
                    new AssemblyName("VitaCrystalChildren"), AssemblyBuilderAccess.Run);
                TypeBuilder child = assembly.DefineDynamicModule("Children").DefineType(
                    "VitaCrystalFiller", TypeAttributes.Public | TypeAttributes.Sealed,
                    entity, new[] { typeof(ICrystalFiller) });
                child.DefineField("CheckedVersion", typeof(int), FieldAttributes.Public);
                child.DefineField("CheckedTypes", typeof(bool), FieldAttributes.Public);
                child.DefineField("GeometryReady", typeof(bool), FieldAttributes.Public);
                child.DefineField("GeometryVersion", typeof(int), FieldAttributes.Public);
                child.DefineField("GeometryRadius", typeof(float), FieldAttributes.Public);
                ConstructorBuilder childConstructor = child.DefineConstructor(MethodAttributes.Public,
                    CallingConventions.Standard, new[] { vector });
                ILGenerator initialize = childConstructor.GetILGenerator();
                initialize.Emit(OpCodes.Ldarg_0);
                initialize.Emit(OpCodes.Ldarg_1);
                initialize.Emit(OpCodes.Call, constructor);
                initialize.Emit(OpCodes.Ret);
                // Only connector entities need this check. Keeping it on their
                // own virtual slot avoids taxing every other Entity.Render.
                MethodInfo baseRender = entity.GetMethod("Render");
                MethodBuilder render = child.DefineMethod("Render",
                    MethodAttributes.Public | MethodAttributes.Virtual | MethodAttributes.HideBySig,
                    typeof(void), Type.EmptyTypes);
                ILGenerator draw = render.GetILGenerator();
                Label visible = draw.DefineLabel();
                draw.Emit(OpCodes.Ldarg_0);
                draw.Emit(OpCodes.Call, typeof(CrystalFillers).GetMethod("OutsideKnown"));
                draw.Emit(OpCodes.Brfalse, visible);
                draw.Emit(OpCodes.Ret);
                draw.MarkLabel(visible);
                draw.Emit(OpCodes.Ldarg_0);
                draw.Emit(OpCodes.Call, baseRender);
                draw.Emit(OpCodes.Ret);
                child.DefineMethodOverride(render, baseRender);
                Type childType = child.CreateType();
                outside = GenerateBounds(game, childType, geometry);
                if (geometry)
                    captureGeometry = GenerateBounds(game, childType, true, true);
                ConstructorInfo taggedConstructor = childType.GetConstructor(new[] { vector });
                var create = new DynamicMethod("VitaCrystalFiller", entity, new[] { vector }, entity, true);
                ILGenerator factory = create.GetILGenerator();
                factory.Emit(OpCodes.Ldarg_0);
                factory.Emit(OpCodes.Newobj, taggedConstructor);
                idleChildren = System.IO.File.Exists("ux0:data/Celeste/crystal-fillers.txt") &&
                    System.IO.File.ReadAllText("ux0:data/Celeste/crystal-fillers.txt").Trim() == "idle";
                if (idleChildren)
                {
                    CrystalBorders.CheckIdleUpdates(game);
                    Type imageType = game.GetType("Monocle.Image", true);
                    object image = Activator.CreateInstance(imageType, new object[] { null });
                    if ((bool) imageType.GetField("Active").GetValue(image))
                        throw new NotSupportedException("Filler images require updates");
                    factory.Emit(OpCodes.Dup);
                    factory.Emit(OpCodes.Ldc_I4_0);
                    factory.Emit(OpCodes.Stfld, entity.GetField("Active"));
                }
                factory.Emit(OpCodes.Ret);
                constructorRoot = create.CreateDelegate(Expression.GetFuncType(vector, entity));
                replacement = RuntimeIL.Rewrite(original, null, prefix: delegate(ILGenerator il)
                {
                    Label normal = il.DefineLabel();
                    il.Emit(OpCodes.Ldsfld, typeof(CrystalFillers).GetField("verifying", All));
                    il.Emit(OpCodes.Brfalse, normal);
                    il.Emit(OpCodes.Ldsfld, typeof(CrystalFillers).GetField("verifiedEntries", All));
                    il.Emit(OpCodes.Ldc_I4_1);
                    il.Emit(OpCodes.Add);
                    il.Emit(OpCodes.Stsfld, typeof(CrystalFillers).GetField("verifiedEntries", All));
                    il.Emit(OpCodes.Ret);
                    il.MarkLabel(normal);
                }, emitInstruction: delegate(ILGenerator il, OpCode code, object operand)
                {
                    if (geometry && code == OpCodes.Ret)
                    {
                        il.Emit(OpCodes.Ldarg_0);
                        il.Emit(OpCodes.Ldfld, spinner.GetField("filler", All));
                        il.Emit(OpCodes.Call, typeof(CrystalFillers).GetMethod("RecordGeometry"));
                        il.Emit(OpCodes.Ret);
                        return true;
                    }
                    if (code != OpCodes.Newobj || !constructor.Equals(operand)) return false;
                    il.Emit(OpCodes.Call, create);
                    return true;
                });
                root = replacement.CreateDelegate(Expression.GetActionType(spinner, vector));
                if (geometry) Console.WriteLine("crystal-fillers: fixed local connector geometry captured");
                return new[] { original.MethodHandle.Value, replacement.MethodHandle.Value };
            }
            catch (Exception error)
            {
                Console.WriteLine("crystal-fillers: setup failed; original retained: " + error);
                return new IntPtr[0];
            }
        }

        static void Verify(bool patched)
        {
            object spinner = FormatterServices.GetUninitializedObject(original.DeclaringType);
            GC.SuppressFinalize(spinner);
            object position = Activator.CreateInstance(original.GetParameters()[0].ParameterType);
            verifying = true;
            verifiedEntries = 0;
            try
            {
                if (patched) original.Invoke(spinner, new[] { position });
                else root.DynamicInvoke(spinner, position);
                if (verifiedEntries != 1) throw new InvalidOperationException("Filler registration wrapper did not run");
            }
            finally { verifying = false; }
            object filler = constructorRoot.DynamicInvoke(position);
            if (!(filler is ICrystalFiller))
                throw new InvalidOperationException("Filler identity was not retained");
            object components = filler.GetType().GetProperty("Components").GetValue(filler, null);
            bool expectedActive = !idleChildren;
            if ((int) components.GetType().GetProperty("Count").GetValue(components, null) != 0 ||
                (bool) filler.GetType().GetField("Active").GetValue(filler) != expectedActive)
                throw new InvalidOperationException("Filler constructor changed its update state");
            VerifyBounds(filler);
            GC.KeepAlive(root);
            GC.KeepAlive(constructorRoot);
        }

        static object Empty(Type type)
        {
            object value = FormatterServices.GetUninitializedObject(type);
            GC.SuppressFinalize(value);
            return value;
        }

        static void VerifyBounds(object filler)
        {
            Assembly game = original.DeclaringType.Assembly;
            Type entity = game.GetType("Monocle.Entity", true);
            Type vector = entity.GetField("Position").FieldType;
            object level = Empty(game.GetType("Celeste.Level", true));
            FieldInfo cameraField = level.GetType().GetField("Camera");
            object camera = Activator.CreateInstance(cameraField.FieldType, 320, 180);
            cameraField.SetValue(level, camera);

            Type textureType = game.GetType("Monocle.MTexture", true);
            object texture = Activator.CreateInstance(textureType);
            PropertyInfo virtualProperty = textureType.GetProperty("Texture");
            object virtualTexture = Empty(virtualProperty.PropertyType);
            FieldInfo gpuTexture = virtualTexture.GetType().GetField("Texture");
            gpuTexture.SetValue(virtualTexture, Empty(gpuTexture.FieldType));
            virtualProperty.GetSetMethod(true).Invoke(texture, new[] { virtualTexture });
            PropertyInfo clip = textureType.GetProperty("ClipRect");
            clip.GetSetMethod(true).Invoke(texture, new[] {
                Activator.CreateInstance(clip.PropertyType, 0, 0, 16, 16)
            });
            object image = Activator.CreateInstance(game.GetType("Monocle.Image", true), new[] { texture });
            entity.GetMethod("Add", new[] { game.GetType("Monocle.Component", true) })
                .Invoke(filler, new[] { image });
            entity.GetProperty("Scene").GetSetMethod(true).Invoke(filler, new[] { level });
            object far = Activator.CreateInstance(vector, 1000f, 1000f);
            entity.GetField("Position").SetValue(filler, far);
            if (captureGeometry != null) RecordGeometry(filler);
            if (!Outside(filler))
                throw new InvalidOperationException("Far filler was not culled");
            // Dispatch through Entity so verification also covers the emitted
            // override. An accidental base render would touch missing GPU state.
            entity.GetMethod("Render").Invoke(filler, null);
            camera.GetType().GetProperty("Position").SetValue(camera, far, null);
            if (Outside(filler))
                throw new InvalidOperationException("Camera re-entry retained stale filler bounds");
        }

        public static void VerifyReference() { Verify(false); }
        public static void VerifyPatched() { Verify(true); }
    }
}
