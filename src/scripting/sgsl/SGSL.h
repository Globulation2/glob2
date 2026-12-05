// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2001-2004 Stephane Magnenat
// Copyright (C) 2001-2004 Luc-Olivier de Charrière
// Copyright (C) 2001-2004 Martin S. Nyffenegger

/*!	\file SGSL.h
	\brief SGSL: Simple Globulation Scripting Language: definition of classes for map scripting
*/

#pragma once
#include "OwnerRandom.h"
#include "EntityReferences.h"

#include <set>

#include <optional>
#include <string>
#include <vector>
#include <map>
#include <stdio.h>
#include "Marshaling.h"
#include "IntBuildingType.h"

namespace GAGCore
{
	class InputStream;
	class OutputStream;
}

struct SGSLToken
{
	enum TokenType
	{
		// Data Types
		NIL=0,
		INT,
		STRING,
		LANG,
		
		// Generic language stuff
		FUNC_CALL=10,

		// Syntactic token
		S_PAROPEN=20,
		S_PARCLOSE,
		S_SEMICOL,
		S_STORY,
		S_EOF,

		// Language keywords
		S_EQUAL=30,
		S_HIGHER,
		S_LOWER,
		S_NOT,

		// Functions
		S_WAIT=50,
		S_SPACE,
		S_TIMER,
		S_SHOW,
		S_HIDE,
		S_ALLIANCE,
		S_GUIENABLE,
		S_GUIDISABLE,
		S_SUMMONUNITS,
		S_SUMMONFLAG,
		S_DESTROYFLAG,
		S_WIN,
		S_LOSE,
		S_LABEL,
		S_JUMP,
		S_SETAREA,
		S_AREA,
		S_ISDEAD,
		S_ALLY,
		S_ENEMY,
		S_ONLY,

		// Constants
		// Units
		S_WORKER=100,
		S_EXPLORER,
		S_WARRIOR,
		// Buildings & Flags
		S_SWARM_B,
		S_FOOD_B,
		S_HEALTH_B,
		S_WALKSPEED_B,
		S_SWIMSPEED_B,
		S_ATTACK_B,
		S_SCIENCE_B,
		S_DEFENCE_B,

		S_EXPLOR_F=S_SWARM_B+IntBuildingType::EXPLORATION_FLAG,
		S_FIGHT_F,
		S_CLEARING_F,
		
		S_WALL_B=S_SWARM_B+IntBuildingType::STONE_WALL,
		S_MARKET_B,

		// GUI elements that can be disabled or enabled
		S_BUILDINGTAB,
		S_FLAGTAB,
		S_TEXTSTATTAB,
		S_GFXSTATTAB,
		S_ALLIANCESCREEN,
	} type;

	struct TokenSymbolLookupTable
	{
		TokenType type;
		const std::string name;
	};

	int value;
	std::string msg;

	//! Constructor, set logic default values
	SGSLToken() { type=NIL; value=0; }
	
	//! Constructor, create a token of type t
	SGSLToken(TokenType t) { type=t; value=0; }

	//! This table is a map table between token type and token names
	static TokenSymbolLookupTable table[];

	//! Returns the type of a given name (parsing phase)
	static TokenType getTypeByName(const std::string name);

	//! Returns the name a of given type (debug & script recreation phase)
	static std::string getNameByType(TokenType type);
};

// generic functions

class Story;
class MapScriptSGSL;
class Game;
class ClientCommandSink;
class ClientRequests;
struct SGSLParseContext;

//! What a running story may touch: the simulation, and the client's
//! presentation through the command sink (never the GUI object directly).
struct StoryContext
{
	Game *game;
	ClientCommandSink *client;
};
enum class SGSLParseStatus;

//! The implementation of a generic function
typedef void (Story::*FunctionImplementation)(StoryContext*);

//! The description of one function argument
struct FunctionArgumentDescription
{
	const int argRangeFirst;	//!< first valid token type for argument, if < 0 invalid argument description
	const int argRangeLast; //!< last valid token type for argument, if < 0 invalid argument description
};

//! All known functions
typedef std::map<std::string, std::pair<const FunctionArgumentDescription*, FunctionImplementation> > Functions;

struct ErrorReport
{
	enum ErrorType
	{
		ET_OK=0,
		ET_INVALID_VALUE,
		ET_SYNTAX_ERROR,
		ET_INVALID_TEAM,
		ET_NO_SUCH_FILE,
		ET_UNDEFINED_AREA_NAME,
		ET_DUPLICATED_AREA_NAME,
		ET_UNDEFINED_LABEL,
		ET_MISSING_PAROPEN,
		ET_MISSING_PARCLOSE,
		ET_MISSING_SEMICOL,
		ET_MISSING_ARGUMENT,
		ET_INVALID_ALLIANCE_LEVEL,
		ET_NOT_VALID_LANG_ID,
		ET_INVALID_ONLY,
		ET_WRONG_FUNCTION_ARGUMENT,
		ET_UNKNOWN,
		ET_NB_ET,
	} type;

	unsigned line;
	unsigned col;
	unsigned pos;

	ErrorReport() { type=ET_UNKNOWN; line=0; col=0; pos=0; }
	ErrorReport(ErrorType et) { type=et; line=0; col=0; pos=0; }

	std::string getErrorString(void) const;
};

// Text parser, returns tokens
class Acquisition
{
public:
	Acquisition(const Functions& functions);
	virtual ~Acquisition(void);

public:
	const SGSLToken *getToken() { return &token; }
	void nextToken();
	bool newFile(const char*);
	unsigned getLine(void) { return lastLine; }
	unsigned getCol(void) { return lastCol; }
	unsigned getPos(void) { return lastPos; }

	virtual int getChar(void) = 0;
	virtual int ungetChar(char c) = 0;

private:
	const Functions& functions;
	SGSLToken token;
	unsigned actLine, actCol, actPos, lastLine, lastCol, lastPos;
	bool newLine;
};

// File parser
class FileAcquisition: public Acquisition
{
public:
	FileAcquisition(const Functions& functions) : Acquisition(functions) { fp=NULL; }
	virtual ~FileAcquisition() { if (fp) fclose(fp); }
	bool open(const std::string filename);

	virtual int getChar(void) { return ::fgetc(fp); }
	virtual int ungetChar(char c) { return ::ungetc(c, fp); }

private:
	FILE *fp;
};

//String parser
class StringAcquisition: public Acquisition
{
public:
	StringAcquisition(const Functions& functions);
	virtual ~StringAcquisition();
	void open(const std::string& text);

	virtual int getChar(void);
	virtual int ungetChar(char c);

private:
	std::string buffer;
	int pos;
};

// Independent story line
class Story
{
	static const bool verbose = false;
public:
	Story(MapScriptSGSL *mapscript);
	virtual ~Story();

public:
	std::vector<SGSLToken> line;
	std::map<std::string, int> labels;
	std::set<int> instructionStarts; //!< Reconstructed from source, never trusted from a save.
	int lineSelector; //!< PC : Program Counter
	int internTimer;
	EntityRandom random;

	void syncStep(StoryContext *gui);
	Sint32 checkSum() { return Uint32(lineSelector) ^ random.checksum(); }

	void sendSpace() { receivedSpace=true; }
	// Token reads from a save. An index past the statement vector is a missing
	// token, not a wild read into the next heap object.
	const SGSLToken& at(int index) const;
	
	
private:
	friend class MapScriptSGSL;
	bool conditionTester(const Game *game, int pc, bool readLevel, bool only);
	void toto(StoryContext* gui);
	void objectiveHidden(StoryContext* gui);
	void objectiveVisible(StoryContext* gui);
	void objectiveComplete(StoryContext* gui);
	void objectiveFailed(StoryContext* gui);
	void hintHidden(StoryContext* gui);
	void hintVisible(StoryContext* gui);
	void setHighlightItem(StoryContext* gui, bool doSet);
	void setGUIChoice(StoryContext* gui, SGSLToken::TokenType object, bool enable);
	void highlightItem(StoryContext* gui);
	void unhighlightItem(StoryContext* gui);
	void highlightUnits(StoryContext* gui);
	void unhighlightUnits(StoryContext* gui);
	void highlightBuildings(StoryContext* gui);
	void unhighlightBuildings(StoryContext* gui);
	void highlightBuildingOnPanel(StoryContext* gui);
	void unhighlightBuildingOnPanel(StoryContext* gui);
	void resetAI(StoryContext* gui);
	
	
	bool testCondition(StoryContext *gui);
	void setAlliance(Game *game);
	void summonUnits(Game *game);
	void summonFlag(Game *game);
	void destroyFlag(Game *game);
	bool waitConditionMet(Game *game);
	bool areaContainsUnit(const Game *game, int &execLine) const;
	int valueOfVariable(const Game *game, SGSLToken::TokenType type, int teamNumber, int level);
	
	MapScriptSGSL *mapscript;
	bool receivedSpace;
};

///These "areas" are now officially deprecated, replaced by "areas" in Map, which operate on a per-square basis
struct Area
{
	int x, y, r;
};

class Building;

//! Number of the editor-set map area called name, or nullopt when no area has that name
std::optional<int> mapAreaNumber(const Game *game, const std::string &name);

typedef std::map<std::string, Area> AreaMap;
using BuildingMap = std::map<std::string, BuildingRef>;

class MapScriptSGSL
{
public:
	MapScriptSGSL();
	~MapScriptSGSL();

public:
	ErrorReport compileScript(Game *game, const char *script);
	ErrorReport compileScript(Game *game);
	ErrorReport loadScript(const std::string filename, Game *game);

	//! Load a script, read source code
	bool load(GAGCore::InputStream *stream, Game *game);
	//! Save a script, write source code
	void save(GAGCore::OutputStream *stream, const Game *game);

	//! One script step. Reads (and consumes) the client's Space acknowledgement
	//! from `requests`; presentation commands go to `client`.
	void syncStep(Game &game, ClientCommandSink &client, ClientRequests &requests);
	Sint32 checkSum();
	void initializeRandom(Uint32 seed);
	bool hasTeamWon(unsigned teamNumber) const;
	bool hasTeamLost(unsigned teamNumber) const;
	int getMainTimer(void) const { return mainTimer; }
	
	/// Adds a team
	void addTeam();
	
	/// Removes the team
	void removeTeam(int n);

	void reset(void);
	//! Exchange prepared runtimes; rebind each story to its resulting owner.
	void swap(MapScriptSGSL& other) noexcept;
	bool isTextShown = false;
	std::string textShown;
	
	//! source code of the script
	std::string sourceCode;

private:
	friend class Story;

	ErrorReport parseScript(Acquisition *donnees, Game *game);
	SGSLParseStatus parseStatement(SGSLParseContext &ctx);
	SGSLParseStatus parseFunctionCall(SGSLParseContext &ctx);
	SGSLParseStatus parseSummonUnits(SGSLParseContext &ctx);
	SGSLParseStatus parseSetArea(SGSLParseContext &ctx);
	SGSLParseStatus parseSummonFlag(SGSLParseContext &ctx);
	SGSLParseStatus parseDestroyFlag(SGSLParseContext &ctx);
	SGSLParseStatus parseAlliance(SGSLParseContext &ctx);
	SGSLParseStatus parseShowLabelJump(SGSLParseContext &ctx);
	SGSLParseStatus parseWait(SGSLParseContext &ctx);
	SGSLParseStatus parseWaitArea(SGSLParseContext &ctx);
	SGSLParseStatus parseWaitComparison(SGSLParseContext &ctx, bool only);
	SGSLParseStatus parseTimer(SGSLParseContext &ctx);
	SGSLParseStatus parseGUIChoice(SGSLParseContext &ctx);
	SGSLParseStatus parseWinLoose(SGSLParseContext &ctx);
	bool areaNameDefined(const Game *game, const std::string &name) const;
	bool testMainTimer(void) const;

	Functions functions;

	int mainTimer = 0;
	std::vector<bool> hasWon, hasLost;

	std::vector<Story> stories;

	AreaMap areas;

	bool decodeState(GAGCore::InputStream *stream, Game *game);

	BuildingMap flags;
};
