#pragma once

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vector>

#include "tgsi/tgsi_text.h"
#include "tgsi/tgsi_dump.h"

#include "codegen/nv50_ir_driver.h"

#include "glsl_frontend.h"

#include "nv_attributes.h"
#include "nv_shader_header.h"
#include "dksh.h"

class DekoCompiler
{
	pipeline_stage m_stage;
	glsl_program m_glsl;
	const struct tgsi_token* m_tgsi;
	unsigned int m_tgsiNumTokens;
	nv50_ir_prog_info m_info;
	void* m_code;
	uint32_t m_codeSize;
	void* m_data;
	uint32_t m_dataSize;

	NvShaderHeader m_nvsh;
	DkshProgramHeader m_dkph;

	void RetrieveAndPadCode();
	void GenerateHeaders();
	bool CompileGlslUnguarded(const char* glsl);

public:
	DekoCompiler(pipeline_stage stage, int optLevel = 3);
	~DekoCompiler();

	// swhd-base patch 15 (nxmulz, our uam fork's -z latte): true = the latte_mul0 / mul_nonIEEE branch pattern
	// "if (a == 0 || b == 0) 0 else a * b" becomes one FMUL.FMZ (Maxwell's 0 * anything = 0), never fused (exact);
	// every other multiply stays IEEE. Before CompileGlsl.
	void SetMulZeroWinsLatte(bool on) { m_info.io.mul_zero_wins_latte = on; m_info.io.mulz_form = 0; }
	unsigned MulzMatched() const { return m_info.io.mulz_matched; }
	unsigned MulzMissed() const { return m_info.io.mulz_missed; }
	bool CompileGlsl(const char* glsl);
	void OutputDksh(const char* dkshFile);
	void WriteDksh(std::vector<uint8_t>& out) const; // SwitchWakerHD patch 2: OutputDksh's bytes, in memory

	// SwitchWakerHD patch 5: true keeps Mesa's built-in functions and type tables between compilers
	// (built once, on the first compile) instead of releasing them in every destructor
	static void SetFrontendResident(bool resident);
	void OutputRawCode(const char* rawFile);
	void OutputTgsi(const char* tgsiFile);
};
