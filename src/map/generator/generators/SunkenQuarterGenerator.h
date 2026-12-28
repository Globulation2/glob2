// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "GenerationRequest.h"
#include "GeneratorDefinition.h"

struct SunkenQuarterOptions
{
	int flood, gardens, ruin, complexity, spacing, size;
	explicit SunkenQuarterOptions(const GenerationRequest &r)
		: flood(r.option("flood-level") - 2), gardens(r.option("garden-density")),
		  ruin(r.option("ruin-density")), complexity(r.option("canal-complexity")),
		  spacing(r.option("district-spacing")), size(r.option("garden-size"))
	{
	}
};

GeneratorDefinition sunkenQuarterDefinition();
