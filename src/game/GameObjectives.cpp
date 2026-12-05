// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2008-2026 Bradley Arsenault

#include "GameObjectives.h"
#include "FileFormatVersions.h"
#include "ScriptNumber.h"
#include "BinaryStream.h"
#include <stdexcept>
#include <cassert>


GameObjectives::GameObjectives() :
	invalidText("invalid")
{
	texts.push_back("[Defeat Your Oppenents]");
	hidden.push_back(false);
	completed.push_back(false);
	failed.push_back(false);
	types.push_back(Primary);
	scriptNumbers.push_back(1);
}



int GameObjectives::getNumberOfObjectives() const
{
	return texts.size();
}



void GameObjectives::addNewObjective(const std::string& objective, bool ishidden, bool complete, bool nfailed, GameObjectiveType type, int scriptNumber)
{
	frozenValue.reset();
	texts.push_back(objective);
	hidden.push_back(ishidden);
	completed.push_back(complete);
	failed.push_back(nfailed);
	types.push_back(type);
	scriptNumbers.push_back(ScriptNumber::clampToWireDomain(scriptNumber));
}



bool GameObjectives::isValidObjectiveIndex(int n) const
{
	// The six vectors are parallel arrays over the same objectives; texts
	// is the reference for the current count.
	assert(hidden.size() == texts.size());
	assert(completed.size() == texts.size());
	assert(failed.size() == texts.size());
	assert(types.size() == texts.size());
	assert(scriptNumbers.size() == texts.size());
	return n >= 0 && n < (int)texts.size();
}



void GameObjectives::removeObjective(int n)
{
	frozenValue.reset();
	if (!isValidObjectiveIndex(n))
		return;
	texts.erase(texts.begin() + n);
	hidden.erase(hidden.begin() + n);
	completed.erase(completed.begin() + n);
	failed.erase(failed.begin() + n);
	types.erase(types.begin() + n);
	scriptNumbers.erase(scriptNumbers.begin() + n);
}



void GameObjectives::setGameObjectiveText(int n, const std::string& objective)
{
	if (!isValidObjectiveIndex(n) || (texts[n] == objective)) return;
	frozenValue.reset();
	if (isValidObjectiveIndex(n))
		texts[n] = objective;
}



const std::string& GameObjectives::getGameObjectiveText(int n) const
{
	if (isValidObjectiveIndex(n))
		return texts[n];
	else
		return invalidText;
}



void GameObjectives::setObjectiveHidden(int n)
{
	if (!isValidObjectiveIndex(n) || (hidden[n])) return;
	frozenValue.reset();
	if (isValidObjectiveIndex(n))
		hidden[n]=true;
}



void GameObjectives::setObjectiveVisible(int n)
{
	if (!isValidObjectiveIndex(n) || (!hidden[n])) return;
	frozenValue.reset();
	if (isValidObjectiveIndex(n))
		hidden[n]=false;
}



bool GameObjectives::isObjectiveVisible(int n) const
{
	if (isValidObjectiveIndex(n))
		return !hidden[n];
	else
		return false;
}




void GameObjectives::setObjectiveComplete(int n)
{
	if (!isValidObjectiveIndex(n) || (completed[n] && !failed[n])) return;
	frozenValue.reset();
	if (isValidObjectiveIndex(n))
	{
		completed[n]=true;
		failed[n]=false;
	}
}



void GameObjectives::setObjectiveIncomplete(int n)
{
	if (!isValidObjectiveIndex(n) || (!completed[n] && !failed[n])) return;
	frozenValue.reset();
	if (isValidObjectiveIndex(n))
	{
		completed[n]=false;
		failed[n]=false;
	}
}



void GameObjectives::setObjectiveFailed(int n)
{
	if (!isValidObjectiveIndex(n) || (!completed[n] && failed[n])) return;
	frozenValue.reset();
	if (isValidObjectiveIndex(n))
	{
		completed[n]=false;
		failed[n]=true;
	}
}



bool GameObjectives::isObjectiveComplete(int n) const
{
	if (isValidObjectiveIndex(n))
		return completed[n];
	else
		return false;
}



bool GameObjectives::isObjectiveFailed(int n) const
{
	if (isValidObjectiveIndex(n))
		return failed[n];
	else
		return false;
}



void GameObjectives::setObjectiveType(int n, GameObjectiveType type)
{
	if (!isValidObjectiveIndex(n) || (types[n] == type)) return;
	frozenValue.reset();
	if (isValidObjectiveIndex(n))
		types[n] = type;
}



GameObjectives::GameObjectiveType GameObjectives::getObjectiveType(int n) const
{
	if (isValidObjectiveIndex(n))
		return types[n];
	else
		return Invalid;
}



void GameObjectives::setScriptNumber(int n, int scriptNumber)
{
	if (!isValidObjectiveIndex(n) || (scriptNumbers[n] == ScriptNumber::clampToWireDomain(scriptNumber))) return;
	frozenValue.reset();
	if (isValidObjectiveIndex(n))
		scriptNumbers[n] = ScriptNumber::clampToWireDomain(scriptNumber);
}



int GameObjectives::getScriptNumber(int n) const
{
	if (isValidObjectiveIndex(n))
		return scriptNumbers[n];
	else
		return InvalidScriptNumber;
}



void GameObjectives::encodeData(GAGCore::OutputStream* stream) const
{
	stream->writeEnterSection("GameObjectives");
	stream->writeUint32(texts.size(), "size");
	for(unsigned int i=0; i<texts.size(); ++i)
	{
		stream->writeEnterSection(i);
		stream->writeText(texts[i], "text");
		stream->writeUint8(hidden[i], "hidden");
		stream->writeUint8(completed[i], "completed");
		stream->writeUint8(failed[i], "failed");
		stream->writeUint8(types[i], "type");
		// Fits by construction: every scriptNumbers entry point clamps to
		// the [0..MaxScriptNumber] Uint8 wire domain.
		stream->writeUint8(scriptNumbers[i], "scriptNumber");
		stream->writeLeaveSection();
	}
	stream->writeLeaveSection();
}



void GameObjectives::decodeData(GAGCore::InputStream* stream, Uint32 versionMinor)
{
	GAGCore::BinaryInputStream::CheckedReads checked(stream);
	GameObjectives restored;
	restored.removeObjective(0);
	stream->readEnterSection("GameObjectives");
	Uint32 size = stream->readUint32("size");
	if (size > 65536) throw std::runtime_error("Too many scenario entries");
	for(unsigned int i=0; i<size; ++i)
	{
		stream->readEnterSection(i);
		restored.texts.push_back(stream->readText("text"));
		restored.hidden.push_back(stream->readUint8("hidden"));
		restored.completed.push_back(stream->readUint8("completed"));
		if(versionMinor>=FILE_FORMAT_VERSION_BRIEFING_HINTS_OBJ_FAILED)
			restored.failed.push_back(stream->readUint8("failed"));
		else
			restored.failed.push_back(false);
		const auto type = stream->readUint8("type");
		if (type > Invalid)
			throw std::runtime_error("Invalid saved objective type");
		restored.types.push_back(static_cast<GameObjectiveType>(type));
		restored.scriptNumbers.push_back(stream->readUint8("scriptNumber"));
		stream->readLeaveSection();
	}
	stream->readLeaveSection();
	*this = std::move(restored);
}



