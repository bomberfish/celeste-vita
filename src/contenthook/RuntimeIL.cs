// Rebuild a supplied method at runtime, replacing selected call sites. No game
// IL or assembly reference is included in the port's managed assembly.
using System;
using System.Collections.Generic;
using System.Reflection;
using System.Reflection.Emit;

namespace CelesteVita
{
    public static class RuntimeIL
    {
        static readonly Dictionary<short, OpCode> Codes = MakeCodes();

        sealed class Instruction
        {
            public int Offset;
            public OpCode Code;
            public object Operand;
        }

        static Dictionary<short, OpCode> MakeCodes()
        {
            var codes = new Dictionary<short, OpCode>();
            foreach (FieldInfo field in typeof(OpCodes).GetFields(BindingFlags.Public | BindingFlags.Static))
            {
                var code = (OpCode) field.GetValue(null);
                codes[code.Value] = code;
            }
            return codes;
        }

        // Constructors are rewritten too (the result takes `this` as its first
        // argument, so a detoured constructor body runs unchanged on the new object).
        public static DynamicMethod Rewrite(MethodBase source, Func<MethodInfo, MethodInfo> replace,
                                             Action<ILGenerator> prefix = null,
                                             Action<ILGenerator, MethodInfo> afterCall = null,
                                             Action<ILGenerator, int, Func<int, Label>> beforeInstruction = null,
                                             bool allowFinally = false,
                                             Func<ILGenerator, OpCode, object, bool> emitInstruction = null)
        {
            MethodBody body = source.GetMethodBody();
            if (body == null || source.ContainsGenericParameters)
                throw new NotSupportedException("Expected a nongeneric method body");

            var cleanups = new List<ExceptionHandlingClause>();
            if (body.ExceptionHandlingClauses.Count != 0)
            {
                // Sequential foreach loops each have their own cleanup. Keep
                // rejecting nested handlers and catches rather than dropping them.
                if (!allowFinally)
                    throw new NotSupportedException("Unsupported exception handlers");
                foreach (ExceptionHandlingClause cleanup in body.ExceptionHandlingClauses)
                    cleanups.Add(cleanup);
                cleanups.Sort((left, right) => left.TryOffset.CompareTo(right.TryOffset));
                int end = 0;
                foreach (ExceptionHandlingClause cleanup in cleanups)
                {
                    if (cleanup.Flags != ExceptionHandlingClauseOptions.Finally ||
                        cleanup.HandlerOffset != cleanup.TryOffset + cleanup.TryLength ||
                        cleanup.TryOffset < end)
                        throw new NotSupportedException("Expected separate contiguous try/finally blocks");
                    end = cleanup.HandlerOffset + cleanup.HandlerLength;
                }
            }

            var parameters = new List<Type>();
            if (!source.IsStatic)
            {
                if (source.DeclaringType.IsValueType)
                    throw new NotSupportedException("Value-type instance methods need a by-reference receiver");
                parameters.Add(source.DeclaringType);
            }
            foreach (ParameterInfo parameter in source.GetParameters())
                parameters.Add(parameter.ParameterType);

            byte[] bytes = body.GetILAsByteArray();
            List<Instruction> instructions = Decode(bytes, source.Module);
            if (cleanups.Count != 0)
            {
                int terminators = 0;
                foreach (Instruction instruction in instructions)
                {
                    if (instruction.Code != OpCodes.Endfinally)
                        continue;
                    terminators++;
                    if (!cleanups.Exists(cleanup => instruction.Offset ==
                        cleanup.HandlerOffset + cleanup.HandlerLength - 1))
                        throw new NotSupportedException("Unsupported early finally terminator");
                }
                if (terminators != cleanups.Count)
                    throw new NotSupportedException("Expected one terminator per finally block");
            }
            Type returnType = source is MethodInfo ? ((MethodInfo) source).ReturnType : typeof(void);
            var result = new DynamicMethod("Vita" + source.Name.TrimStart('.'), returnType,
                                           parameters.ToArray(), source.DeclaringType, true);
            ILGenerator il = result.GetILGenerator();
            foreach (LocalVariableInfo local in body.LocalVariables)
                il.DeclareLocal(local.LocalType, local.IsPinned);
            result.InitLocals = body.InitLocals;

            var labels = new Dictionary<int, Label>();
            foreach (Instruction instruction in instructions)
                labels.Add(instruction.Offset, il.DefineLabel());
            labels.Add(bytes.Length, il.DefineLabel());
            if (prefix != null)
                prefix(il);

            foreach (Instruction instruction in instructions)
            {
                foreach (ExceptionHandlingClause cleanup in cleanups)
                {
                    if (instruction.Offset == cleanup.HandlerOffset + cleanup.HandlerLength)
                        il.EndExceptionBlock();
                    if (instruction.Offset == cleanup.TryOffset)
                        il.BeginExceptionBlock();
                    if (instruction.Offset == cleanup.HandlerOffset)
                        il.BeginFinallyBlock();
                }
                il.MarkLabel(labels[instruction.Offset]);
                // Callers may branch around verified, stack-balanced sections.
                // Labels are resolved here so inserted code cannot use byte offsets.
                if (beforeInstruction != null)
                    beforeInstruction(il, instruction.Offset, offset => labels[offset]);
                OpCode code = instruction.Code;
                object operand = instruction.Operand;
                // EndExceptionBlock emits the finally terminator itself.
                if (cleanups.Count != 0 && code == OpCodes.Endfinally)
                    continue;
                if (emitInstruction != null && emitInstruction(il, code, operand))
                    continue;
                switch (code.OperandType)
                {
                    case OperandType.InlineNone:
                        il.Emit(code);
                        break;
                    case OperandType.ShortInlineBrTarget:
                    case OperandType.InlineBrTarget:
                        if (code.OperandType == OperandType.ShortInlineBrTarget)
                        {
                            // Long branches remain valid when the prefix/call sites grow.
                            foreach (OpCode candidate in Codes.Values)
                                if (candidate.Name == code.Name.Substring(0, code.Name.Length - 2))
                                {
                                    code = candidate;
                                    break;
                                }
                        }
                        il.Emit(code, labels[(int) operand]);
                        break;
                    case OperandType.InlineSwitch:
                        var targets = (int[]) operand;
                        var switchLabels = new Label[targets.Length];
                        for (int i = 0; i < targets.Length; i++)
                            switchLabels[i] = labels[targets[i]];
                        il.Emit(code, switchLabels);
                        break;
                    case OperandType.InlineMethod:
                        var method = operand as MethodInfo;
                        MethodInfo replacement = method == null || replace == null ? null : replace(method);
                        if (replacement != null)
                            il.Emit(OpCodes.Call, replacement);
                        else if (method != null)
                            il.Emit(code, method);
                        else
                            il.Emit(code, (ConstructorInfo) operand);
                        if (method != null && afterCall != null)
                            afterCall(il, method);
                        break;
                    case OperandType.InlineField:
                        il.Emit(code, (FieldInfo) operand);
                        break;
                    case OperandType.InlineType:
                        il.Emit(code, (Type) operand);
                        break;
                    case OperandType.InlineTok:
                        if (operand is Type) il.Emit(code, (Type) operand);
                        else if (operand is FieldInfo) il.Emit(code, (FieldInfo) operand);
                        else if (operand is MethodInfo) il.Emit(code, (MethodInfo) operand);
                        else il.Emit(code, (ConstructorInfo) operand);
                        break;
                    case OperandType.InlineString:
                        il.Emit(code, (string) operand);
                        break;
                    case OperandType.ShortInlineVar:
                        il.Emit(code, (byte) operand);
                        break;
                    case OperandType.InlineVar:
                        il.Emit(code, (short) operand);
                        break;
                    case OperandType.ShortInlineI:
                        il.Emit(code, (sbyte) operand);
                        break;
                    case OperandType.InlineI:
                        il.Emit(code, (int) operand);
                        break;
                    case OperandType.InlineI8:
                        il.Emit(code, (long) operand);
                        break;
                    case OperandType.ShortInlineR:
                        il.Emit(code, (float) operand);
                        break;
                    case OperandType.InlineR:
                        il.Emit(code, (double) operand);
                        break;
                    default:
                        throw new NotSupportedException("Unsupported IL operand: " + code.OperandType);
                }
            }
            foreach (ExceptionHandlingClause cleanup in cleanups)
                if (cleanup.HandlerOffset + cleanup.HandlerLength == bytes.Length)
                    il.EndExceptionBlock();
            il.MarkLabel(labels[bytes.Length]);
            return result;
        }

        static List<Instruction> Decode(byte[] bytes, Module module)
        {
            var result = new List<Instruction>();
            for (int offset = 0; offset < bytes.Length;)
            {
                var instruction = new Instruction { Offset = offset };
                short value = bytes[offset++];
                if (value == 0xfe)
                    value = (short) (0xfe00 | bytes[offset++]);
                instruction.Code = Codes[value];
                switch (instruction.Code.OperandType)
                {
                    case OperandType.InlineNone:
                        break;
                    case OperandType.ShortInlineBrTarget:
                        instruction.Operand = offset + 1 + (sbyte) bytes[offset];
                        offset++;
                        break;
                    case OperandType.InlineBrTarget:
                        instruction.Operand = offset + 4 + BitConverter.ToInt32(bytes, offset);
                        offset += 4;
                        break;
                    case OperandType.InlineSwitch:
                        int count = BitConverter.ToInt32(bytes, offset);
                        offset += 4;
                        int end = checked(offset + count * 4);
                        var targets = new int[count];
                        for (int i = 0; i < count; i++, offset += 4)
                            targets[i] = end + BitConverter.ToInt32(bytes, offset);
                        instruction.Operand = targets;
                        break;
                    case OperandType.InlineString:
                        instruction.Operand = module.ResolveString(BitConverter.ToInt32(bytes, offset));
                        offset += 4;
                        break;
                    case OperandType.InlineMethod:
                    case OperandType.InlineField:
                    case OperandType.InlineType:
                    case OperandType.InlineTok:
                        instruction.Operand = module.ResolveMember(BitConverter.ToInt32(bytes, offset));
                        offset += 4;
                        break;
                    case OperandType.ShortInlineVar:
                        instruction.Operand = bytes[offset++];
                        break;
                    case OperandType.InlineVar:
                        instruction.Operand = BitConverter.ToInt16(bytes, offset);
                        offset += 2;
                        break;
                    case OperandType.ShortInlineI:
                        instruction.Operand = (sbyte) bytes[offset++];
                        break;
                    case OperandType.InlineI:
                        instruction.Operand = BitConverter.ToInt32(bytes, offset);
                        offset += 4;
                        break;
                    case OperandType.InlineI8:
                        instruction.Operand = BitConverter.ToInt64(bytes, offset);
                        offset += 8;
                        break;
                    case OperandType.ShortInlineR:
                        instruction.Operand = BitConverter.ToSingle(bytes, offset);
                        offset += 4;
                        break;
                    case OperandType.InlineR:
                        instruction.Operand = BitConverter.ToDouble(bytes, offset);
                        offset += 8;
                        break;
                    default:
                        throw new NotSupportedException("Unsupported IL operand: " + instruction.Code.OperandType);
                }
                result.Add(instruction);
            }
            return result;
        }
    }
}
