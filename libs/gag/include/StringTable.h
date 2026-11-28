// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2001-2004 Stephane Magnenat & Luc-Olivier de Charrière

#pragma once

#include <functional>
#include <vector>
#include <bitset>
#include <cstdint>
#include <map>
#include <string>

namespace GAGCore
{
	class OneStringToken
	{
	public:
		std::vector<std::string> data;
	};
	
	class StringTable
	{
	public:
		StringTable();
		~StringTable();
		void setLang(int l) { actLang = l; touch(); }
		void setDefaultLang(int l) { defaultLang = l; touch(); }
		//! Changes whenever lookups may return different text: language
		//! selection or reloading. Unique across tables, so callers can memoize
		//! values derived from translations by this number alone.
		std::uint64_t revision() const { return revisionNumber; }
		int getLang(void) { return actLang; }
		int getLangCode(const std::string & lang) { return languageCodes[lang]; }
		bool hasLanguage(const std::string & lang) const { return languageCodes.count(lang) != 0; }
		bool isLangComplete(int l) { return !incomplete[l]; }
		int getNumberOfLanguage(void) { return languageCount; }
		bool loadIncompleteList(const std::string filename);
		//! `progress`, if given, receives the fraction (0 to 1) of the
		//! translation files read so far.
		bool load(const std::string filename, const std::function<void(float)> &progress = {});
		//! Owned heap bytes of the loaded strings (performance telemetry; read-only).
		std::size_t memoryBytes() const;
		const std::string getString(const std::string stringname) const;
		bool doesStringExist(const std::string stringname) const;
		const std::string getStringInLang(const std::string stringname, int lang) const;
		void print();
	
	private:
		void touch();
		std::uint64_t revisionNumber;
		std::vector<OneStringToken *> strings;
		std::map<std::string, size_t> stringAccess;
		std::map<std::string, int> languageCodes;
		int actLang;
		int defaultLang;
		int languageCount;
		std::vector<bool> incomplete;
		
	public:
		enum {AI_NAME_SIZE=4};
	};

}

