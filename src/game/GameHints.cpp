// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2008-2026 Bradley Arsenault

#include "GameHints.h"
#include "ScriptNumber.h"
#include "BinaryStream.h"
#include <stdexcept>
#include <cassert>

GameHints::GameHints()
{
	
}



int GameHints::getNumberOfHints() const
{
	return static_cast<int>(texts.size());
}



void GameHints::addNewHint(const std::string& hint, bool nhidden, int scriptNumber)
{
	frozenValue.reset();
	texts.push_back(hint);
	hidden.push_back(nhidden);
	scriptNumbers.push_back(ScriptNumber::clampToWireDomain(scriptNumber));
}



void GameHints::removeHint(int n)
{
	frozenValue.reset();
	texts.erase(texts.begin() + n);
	hidden.erase(hidden.begin() + n);
	scriptNumbers.erase(scriptNumbers.begin() + n);
}



void GameHints::setGameHintText(int n, const std::string& hint)
{
	if (n >= 0 && n < int(texts.size()) && (texts[n] == hint)) return;
	frozenValue.reset();
	assert (n < (int)texts.size());
	texts[n]=hint;
}



const std::string& GameHints::getGameHintText(int n) const
{
	assert (n < (int)texts.size());
	return texts[n];
}



void GameHints::setHintHidden(int n)
{
	if (n >= 0 && n < int(texts.size()) && (hidden[n])) return;
	frozenValue.reset();
	if (n >= 0 && n < (int)hidden.size())
		hidden[n]=true;
}



void GameHints::setHintVisible(int n)
{
	if (n >= 0 && n < int(texts.size()) && (!hidden[n])) return;
	frozenValue.reset();
	if (n >= 0 && n < (int)hidden.size())
		hidden[n]=false;
}



bool GameHints::isHintVisible(int n) const
{
	if (n >= 0 && n < (int)hidden.size())
		return !hidden[n];
	else
		return false;
}



void GameHints::setScriptNumber(int n, int scriptNumber)
{
	if (n >= 0 && n < int(texts.size()) && (scriptNumbers[n] == ScriptNumber::clampToWireDomain(scriptNumber))) return;
	frozenValue.reset();
	assert(n < (int)scriptNumbers.size());
	scriptNumbers[n]=ScriptNumber::clampToWireDomain(scriptNumber);
}



int GameHints::getScriptNumber(int n) const
{
	assert(n < (int)scriptNumbers.size());
	return scriptNumbers[n];
}



void GameHints::encodeData(GAGCore::OutputStream* stream) const
{
	stream->writeEnterSection("GameHints");
	stream->writeUint32(texts.size(), "size");
	for(unsigned int i=0; i<texts.size(); ++i)
	{
		stream->writeEnterSection(i);
		stream->writeText(texts[i], "text");
		stream->writeUint8(hidden[i], "hidden");
		// Fits by construction: every scriptNumbers entry point clamps to
		// the [0..MaxScriptNumber] Uint8 wire domain.
		stream->writeUint8(scriptNumbers[i], "scriptNumber");
		stream->writeLeaveSection();
	}
	stream->writeLeaveSection();
}



void GameHints::decodeData(GAGCore::InputStream* stream, Uint32 versionMinor)
{
	GAGCore::BinaryInputStream::CheckedReads checked(stream);
	GameHints restored;
	stream->readEnterSection("GameHints");
	Uint32 size = stream->readUint32("size");
	if (size > 65536) throw std::runtime_error("Too many scenario entries");
	for(unsigned int i=0; i<size; ++i)
	{
		stream->readEnterSection(i);
		restored.texts.push_back(stream->readText("text"));
		restored.hidden.push_back(stream->readUint8("hidden"));
		restored.scriptNumbers.push_back(stream->readUint8("scriptNumber"));
		stream->readLeaveSection();
	}
	stream->readLeaveSection();
	*this = std::move(restored);
}




