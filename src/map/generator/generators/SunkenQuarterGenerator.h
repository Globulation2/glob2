// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "GenerationRequest.h"
#include "GeneratorDefinition.h"

struct SunkenQuarterOptions
{
	int flood, gardens, ruin;
	explicit SunkenQuarterOptions(const GenerationRequest &r)
		: flood(r.option("flood-level") - 2), gardens(r.option("garden-density")),
		  ruin(r.option("ruin-density"))
	{
	}
};

GeneratorDefinition sunkenQuarterDefinition();
