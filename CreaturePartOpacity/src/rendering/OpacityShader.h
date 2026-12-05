#pragma once

#include <d3d9.h>

#include <algorithm>
#include <array>
#include <vector>

namespace OpacityShader
{
    inline constexpr size_t maxRegions = 16;
    // Pixel shader model 3 provides float constants c0 through c223
    inline constexpr UINT constantCount = 224;

    // Direct3D splits the register type across two fields in each operand token
    inline DWORD RegisterType(DWORD token)
    {
        return ((token & D3DSP_REGTYPE_MASK) >> D3DSP_REGTYPE_SHIFT) |
            ((token & D3DSP_REGTYPE_MASK2) >> D3DSP_REGTYPE_SHIFT2);
    }

    inline DWORD Register(DWORD type, DWORD index)
    {
        return 0x80000000u | index | ((type << D3DSP_REGTYPE_SHIFT) & D3DSP_REGTYPE_MASK) |
            ((type << D3DSP_REGTYPE_SHIFT2) & D3DSP_REGTYPE_MASK2);
    }

    // Each output component uses two bits to select one of the four input components
    inline constexpr DWORD Swizzle(DWORD x, DWORD y, DWORD z, DWORD w)
    {
        return (x | y << 2 | z << 4 | w << 6) << D3DSP_SWIZZLE_SHIFT;
    }

    inline DWORD Instruction(DWORD opcode, DWORD operands)
    {
        return opcode | (operands << D3DSI_INSTLENGTH_SHIFT);
    }

    // Comment tokens encode a payload size instead of the ordinary instruction length
    inline size_t OperandCount(DWORD instruction)
    {
        return (instruction & D3DSI_OPCODE_MASK) == D3DSIO_COMMENT
            ? ((instruction & D3DSI_COMMENTSIZE_MASK) >> D3DSI_COMMENTSIZE_SHIFT)
            : ((instruction & D3DSI_INSTLENGTH_MASK) >> D3DSI_INSTLENGTH_SHIFT);
    }

    inline bool SetupInstruction(DWORD opcode)
    {
        return opcode == D3DSIO_COMMENT || opcode == D3DSIO_DCL ||
            opcode == D3DSIO_DEF || opcode == D3DSIO_DEFI || opcode == D3DSIO_DEFB;
    }

    inline constexpr DWORD xy = D3DSP_WRITEMASK_0 | D3DSP_WRITEMASK_1;

    inline DWORD TexcoordSemantic(DWORD index)
    {
        return 0x80000000u | D3DDECLUSAGE_TEXCOORD | (index << D3DSP_DCL_USAGEINDEX_SHIFT);
    }

    inline bool RelayVertexUv(const std::vector<DWORD>& source, DWORD texcoord, std::vector<DWORD>& program)
    {
        // Pass TEXCOORD0 through an unused output so the mask shader can read it
        if (source.empty() || source.front() != D3DVS_VERSION(3, 0))
            return false;
        std::array<bool, 16> usedInputs{};
        std::array<bool, 12> usedOutputs{};
        DWORD uv = 0;
        size_t insertion = 1;
        for (size_t i = 1; i < source.size();)
        {
            const DWORD opcode = source[i] & D3DSI_OPCODE_MASK;
            if (!SetupInstruction(opcode))
                break;
            const size_t operands = OperandCount(source[i]);
            if (operands >= source.size() - i)
                return false;
            if (opcode == D3DSIO_DCL && operands == 2)
            {
                const DWORD semantic = source[i + 1] & (D3DSP_DCL_USAGE_MASK | D3DSP_DCL_USAGEINDEX_MASK);
                const DWORD destination = source[i + 2];
                const DWORD index = destination & D3DSP_REGNUM_MASK;
                if (RegisterType(destination) == D3DSPR_INPUT && index < usedInputs.size())
                {
                    usedInputs[index] = true;
                    if (semantic == D3DDECLUSAGE_TEXCOORD)
                        uv = Register(D3DSPR_INPUT, index);
                }
                if (RegisterType(destination) == D3DSPR_OUTPUT && index < usedOutputs.size())
                {
                    usedOutputs[index] = true;
                    if (semantic == (TexcoordSemantic(texcoord) & (D3DSP_DCL_USAGE_MASK | D3DSP_DCL_USAGEINDEX_MASK)))
                        return false;
                }
            }
            i += operands + 1;
            insertion = i;
        }
        const auto freeOutput = std::find(usedOutputs.begin(), usedOutputs.end(), false);
        const auto freeInput = std::find(usedInputs.begin(), usedInputs.end(), false);
        if (freeOutput == usedOutputs.end() || (!uv && freeInput == usedInputs.end()) || insertion == source.size())
            return false;

        // Keep the original declarations and copy the mesh UV before the native shader changes it
        program.assign(source.begin(), source.begin() + insertion);
        if (!uv)
        {
            uv = Register(D3DSPR_INPUT, static_cast<DWORD>(freeInput - usedInputs.begin()));
            program.insert(program.end(), {Instruction(D3DSIO_DCL, 2), TexcoordSemantic(0), uv | D3DSP_WRITEMASK_ALL});
        }
        const DWORD output = Register(D3DSPR_OUTPUT, static_cast<DWORD>(freeOutput - usedOutputs.begin()));
        program.insert(program.end(), {
            Instruction(D3DSIO_DCL, 2), TexcoordSemantic(texcoord), output | xy,
            Instruction(D3DSIO_MOV, 2), output | xy, uv | D3DVS_NOSWIZZLE
        });
        program.insert(program.end(), source.begin() + insertion, source.end());
        return true;
    }

    inline bool MakeMaskShader(const std::vector<DWORD>& source, size_t count, bool keepInside,
        UINT& constantStart, std::vector<DWORD>& program, DWORD relayedTexcoord = 0)
    {
        if (source.empty() || source.front() != D3DPS_VERSION(3, 0) || count == 0 || count > maxRegions)
            return false;

        std::array<bool, constantCount> constants{};
        std::array<bool, 10> usedInputs{};
        DWORD uv = 0;
        size_t insertion = 1;
        size_t end = 1;
        bool seenExecutable = false;
        for (size_t i = 1; i < source.size();)
        {
            const DWORD opcode = source[i] & D3DSI_OPCODE_MASK;
            if (opcode == D3DSIO_END)
            {
                end = i;
                break;
            }
            const size_t operands = OperandCount(source[i]);
            if (operands >= source.size() - i)
                return false;

            if (opcode == D3DSIO_DCL && operands == 2)
            {
                const DWORD semantic = source[i + 1];
                const DWORD destination = source[i + 2];
                const DWORD index = destination & D3DSP_REGNUM_MASK;
                if (RegisterType(destination) == D3DSPR_INPUT && index < usedInputs.size())
                {
                    usedInputs[index] = true;
                    if ((semantic & D3DSP_DCL_USAGE_MASK) == D3DDECLUSAGE_TEXCOORD)
                    {
                        const DWORD coord = (semantic & D3DSP_DCL_USAGEINDEX_MASK) >> D3DSP_DCL_USAGEINDEX_SHIFT;
                        if (relayedTexcoord && coord == relayedTexcoord)
                            return false;
                        if (!relayedTexcoord && coord == 0 && (destination & xy) == xy)
                            uv = Register(D3DSPR_INPUT, index);
                    }
                }
            }
            if (!SetupInstruction(opcode))
                seenExecutable = true;
            if (!seenExecutable)
                insertion = i + operands + 1;

            if (opcode != D3DSIO_COMMENT && opcode != D3DSIO_DCL)
            {
                const size_t registerOperands = (opcode == D3DSIO_DEF || opcode == D3DSIO_DEFI ||
                    opcode == D3DSIO_DEFB) ? 1 : operands;
                for (size_t operand = 1; operand <= registerOperands && operand <= operands; ++operand)
                {
                    const DWORD token = source[i + operand];
                    if (RegisterType(token) != D3DSPR_CONST)
                        continue;

                    // A relative register can read constants that look unused in this scan
                    if (token & D3DSHADER_ADDRESSMODE_MASK)
                        return false;

                    const auto number = token & D3DSP_REGNUM_MASK;
                    if (number < constants.size())
                        constants[number] = true;
                }
            }
            i += operands + 1;
        }
        const auto freeInput = std::find(usedInputs.begin(), usedInputs.end(), false);
        if (insertion > end || !seenExecutable ||
            (relayedTexcoord ? freeInput == usedInputs.end() : !uv))
            return false;

        // Reserve one consecutive float register per UV rectangle without overwriting native constants
        int start = static_cast<int>(constants.size() - count);
        for (; start >= 0; --start)
        {
            bool available = true;
            for (size_t i = 0; i < count; ++i)
                available &= !constants[start + i];
            if (available)
                break;
        }
        if (start < 0)
            return false;
        constantStart = static_cast<UINT>(start);
        program.assign(source.begin(), source.begin() + insertion);
        if (relayedTexcoord)
        {
            uv = Register(D3DSPR_INPUT, static_cast<DWORD>(freeInput - usedInputs.begin()));
            program.insert(program.end(),
                {Instruction(D3DSIO_DCL, 2), TexcoordSemantic(relayedTexcoord), uv | xy});
        }

        // r0 is free here, before spores shader starts
        // A negative distance to any edge means uv is outside the rectangle
        // Use the nearest rectangle edge to decide which pixels to discard
        const DWORD scratch = Register(D3DSPR_TEMP, 0);
        const DWORD negative = D3DSPSM_NEG;
        const DWORD x = scratch | Swizzle(0, 0, 0, 0);
        const DWORD y = scratch | Swizzle(1, 1, 1, 1);
        const DWORD z = scratch | Swizzle(2, 2, 2, 2);
        const DWORD w = scratch | Swizzle(3, 3, 3, 3);
        const DWORD writeX = scratch | D3DSP_WRITEMASK_0;
        for (size_t i = 0; i < count; ++i)
        {
            const DWORD rect = Register(D3DSPR_CONST, constantStart + static_cast<DWORD>(i));
            program.insert(program.end(), {
                Instruction(D3DSIO_ADD, 3), scratch | D3DSP_WRITEMASK_0 | D3DSP_WRITEMASK_1,
                    uv | D3DVS_NOSWIZZLE, rect | D3DVS_NOSWIZZLE | negative,
                Instruction(D3DSIO_ADD, 3), scratch | D3DSP_WRITEMASK_2 | D3DSP_WRITEMASK_3,
                    rect | D3DVS_NOSWIZZLE, uv | Swizzle(0, 1, 0, 1) | negative,
                Instruction(D3DSIO_MIN, 3), writeX, x, y,
                Instruction(D3DSIO_MIN, 3), writeX, x, z,
                Instruction(D3DSIO_MIN, 3), writeX, x, w,
                Instruction(D3DSIO_MOV, 2), scratch | D3DSP_WRITEMASK_ALL, x | (keepInside ? 0 : negative),
                Instruction(D3DSIO_TEXKILL, 1), scratch | D3DSP_WRITEMASK_ALL
            });
        }
        program.insert(program.end(), source.begin() + insertion, source.end());
        return true;
    }
}
