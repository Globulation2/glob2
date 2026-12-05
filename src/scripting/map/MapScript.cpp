// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2008-2026 Bradley Arsenault

#include "MapScript.h"
#include "Game.h"
#include "sim/ClientCommandSink.h"
#include "sim/ClientRequests.h"
#include "FileFormatVersions.h"
#include <assert.h>
#include <iostream>
#include <type_traits>
#include <utility>

#include "BinaryStream.h"

MapScript::MapScript(Game* game, ClientCommandSink* client):
	usl(game, client), game(game), client(client)
{
	mode = USL;
}

void MapScript::reset()
{
	script.clear();
	mode = USL;
	javascript.reset();
	jsError = MapScriptError();
	usl.compileCode(script);
}



void MapScript::encodeData(GAGCore::OutputStream* stream) const
{
	stream->writeEnterSection("MapScript");
	stream->writeText(script, "script");
	stream->writeUint8(static_cast<Uint8>(mode), "mode");
	if(mode==JavaScript) javascript.save(stream);
	else usl.encodeData(stream);
	stream->writeLeaveSection();
}



bool MapScript::decodeData(GAGCore::InputStream* stream, Uint32 versionMinor)
{
	GAGCore::BinaryInputStream::CheckedReads checked(stream);
	stream->readEnterSection("MapScript");
	auto source = stream->readText("script");
	if (source.find('\0') != std::string::npos)
	{
		std::cerr << "MapScript::decodeData(): script contains an embedded NUL." << std::endl;
		stream->readLeaveSection();
		return false;
	}
	const Uint8 rawMode = stream->readUint8("mode");
	if (rawMode != static_cast<Uint8>(USL) &&
		(versionMinor < FILE_FORMAT_VERSION_JAVASCRIPT || rawMode != static_cast<Uint8>(JavaScript)))
	{
		std::cerr << "MapScript::decodeData(): unknown map script mode " << static_cast<unsigned>(rawMode) << " (corrupt or newer-version file)." << std::endl;
		stream->readLeaveSection();
		return false;
	}
	MapScript restored(game, client);
	restored.script = std::move(source);
	restored.mode = static_cast<MapScriptMode>(rawMode);
	if (restored.mode == JavaScript)
	{
		restored.javascript.validate(restored.script);
		restored.javascript.load(stream);
	}
	else
	{
		if (!restored.usl.compileCode(restored.script))
		{
			stream->readLeaveSection();
			return false;
		}
		restored.usl.decodeData(stream, versionMinor);
	}
	stream->readLeaveSection();
	swapState(restored);
	return true;
}



const std::string& MapScript::getMapScript() const
{
	return script;
}



void MapScript::setMapScript(const std::string& newScript)
{
	script = newScript;
}


void MapScript::setMapScriptMode(MapScript::MapScriptMode newMode) noexcept
{
	mode = newMode;
	if (mode == JavaScript && client)
	{
		// An SGSL space wait must not intercept input while that payload is dormant.
		if (game && game->clientRequests)
			game->clientRequests->discardScriptSpace();
		client->setSwallowSpaceKey(false);
	}
}



bool MapScript::compileCode()
{
	if(mode == JavaScript)
	{
		try{javascript.validate(script);javascript.reset();jsError=MapScriptError();return true;}
		catch(const std::exception& ex){jsError=MapScriptError(0,0,ex.what());return false;}
	}
	if(mode == USL)
	{
		return usl.compileCode(script);
	}
	std::cerr << "MapScript::compileCode(): mode unknown." << std::endl;
	assert(false);
	return false;
}


bool MapScript::replaceSource(MapScriptMode newMode, const std::string& newScript,
							 MapScriptError& error)
{
	auto candidate = prepareSource(newMode, newScript, error);
	if (!candidate)
		return false;
	commitPrepared(*candidate);
	return true;
}

std::unique_ptr<MapScript> MapScript::prepareSource(MapScriptMode newMode,
		const std::string& newScript, MapScriptError& error) const
{
	auto candidate = std::make_unique<MapScript>(game, client);
	// Preparing a draft must not clear the GUI's legacy space-wait flags.
	// The public mode setter applies that presentation change only on commit.
	candidate->mode = newMode;
	candidate->script = newScript;
	if (!candidate->compileCode())
	{
		error = candidate->getError();
		return nullptr;
	}
	return candidate;
}

void MapScript::commitPrepared(MapScript& candidate) noexcept
{
	swapState(candidate);
	setMapScriptMode(mode);
}

void MapScript::swapState(MapScript& candidate) noexcept
{
	assert(game == candidate.game && client == candidate.client);
	static_assert(std::is_nothrow_swappable_v<Script::JavaScriptMap>);
	static_assert(std::is_nothrow_swappable_v<MapScriptError>);
	script.swap(candidate.script);
	usl.swap(candidate.usl);
	std::swap(javascript, candidate.javascript);
	std::swap(jsError, candidate.jsError);
	std::swap(mode, candidate.mode);
}

const MapScriptError& MapScript::getError() const
{
	return mode==JavaScript?jsError:usl.getError();
}

void MapScript::syncStep(ClientCommandSink *target)
{
	if(mode==JavaScript) javascript.step(script,*game,*target);
	else usl.syncStep();
}



Uint32 MapScript::checkSum() const
{
 if(mode!=JavaScript)return 0;
 Uint32 h=javascript.checksum(client ? game : nullptr);for(unsigned char c:script)h=(h^c)*16777619u;return h;
}
bool MapScript::buildingAllowed(const std::string& name,bool flag) const
{
 return mode!=JavaScript || javascript.buildingAllowed(name,flag);
}

void MapScript::restorePresentation(ClientCommandSink& target) const
{
 if (mode == JavaScript) javascript.present(target, false);
}
