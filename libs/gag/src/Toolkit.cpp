// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2001-2004 Stephane Magnenat & Luc-Olivier de Charrière

#include <Toolkit.h>
#include <PerformanceTelemetry.h>
#include <StringTable.h>
#include <FileManager.h>
#include <assert.h>
#include <iostream>
#include <stdexcept>
#include "TrueTypeFont.h"
#include <AssetLoader.h>
#include <memory>
#include <SpriteLoad.h>
#include <SDL3/SDL_log.h>
#include <chrono>
#include <algorithm>
#include <set>

#include <GraphicContext.h>

namespace GAGCore
{
	namespace {
        std::unique_ptr<AssetLoader> assetLoader;
        std::map<std::string, std::unique_ptr<SpriteLoad>> loadingSprites;
        std::set<std::string> failedSprites;
        // Progress units (SpriteLoad::progressTotal) of the sprite loads that have finished.
        double completedSpriteWork = 0;
    }
	AssetLoader &Toolkit::assets()
	{
		if (!assetLoader) assetLoader = std::make_unique<AssetLoader>(*fileManager, AssetLoader::Options::environment());
		return *assetLoader;
	}
	Toolkit::SpriteMap Toolkit::spriteMap;
	Toolkit::FontMap Toolkit::fontMap;
	GraphicContext *Toolkit::gc = NULL;
	FileManager *Toolkit::fileManager = NULL;
	StringTable *Toolkit::strings = NULL;
	namespace
	{
	// Translations are loaded once and read on the main thread.
	void stringMemory(void *table, PerformanceTelemetry::MemoryTally &tally)
	{
		tally.add(PerformanceTelemetry::Id::MemoryUIText, static_cast<StringTable *>(table)->memoryBytes());
	}
	}
	
	void Toolkit::init(const char *gameName)
	{
		if (!fileManager)
		{
			fileManager = new FileManager(gameName);
			strings = new StringTable();
			PerformanceTelemetry::registerMemorySource(stringMemory, strings);
		}
		else
			assert(false);
	}
	
	GraphicContext *Toolkit::initGraphic(int w, int h, unsigned int flags, const std::string title, const std::string icon)
	{
		gc = new GraphicContext(w, h, flags, title, icon);
		return gc;
	}
	
	void Toolkit::close(void)
	{
        loadingSprites.clear();
        failedSprites.clear();
		assetLoader.reset();
        completedSpriteWork = 0;
		for (SpriteMap::iterator it=spriteMap.begin(); it!=spriteMap.end(); ++it)
			delete (*it).second;
		spriteMap.clear();
		for (FontMap::iterator it=fontMap.begin(); it!=fontMap.end(); ++it)
			delete (*it).second;
		fontMap.clear();
		
        // Graphics retirement drains completed asynchronous screenshots and
        // still needs the file manager after sprite/font resources retire.
        if (gc)
        {
            delete gc;
            gc = NULL;
        }
        if (fileManager)
        {
            delete fileManager;
            fileManager = NULL;
            PerformanceTelemetry::unregisterMemorySource(stringMemory, strings);
            delete strings;
            strings = NULL;
        }
	}
	
    void Toolkit::requestSprite(const std::string& name, bool variableAtlas)
    {
        if (spriteMap.contains(name) || loadingSprites.contains(name)) return;
        failedSprites.erase(name);
        loadingSprites[name] = std::make_unique<SpriteLoad>(name, variableAtlas);
    }
    bool Toolkit::spriteLoading(const std::string& name) { return loadingSprites.contains(name); }
    bool Toolkit::spriteFailed(const std::string& name) { return failedSprites.contains(name); }
    Sprite *Toolkit::findSprite(const std::string& name)
    {
        auto found = spriteMap.find(name);
        return found == spriteMap.end() ? nullptr : found->second;
    }
    bool Toolkit::pollAssets(unsigned budgetMs)
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(budgetMs);
        auto remaining = [&] {
            return std::max(std::chrono::milliseconds::zero(),
                std::chrono::ceil<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now()));
        };
        // A low-memory trim frees its next bounded step once a frame.
        if (gc) gc->servicePresentationTrim();
        // Consume ready HD output before more reads/decodes can spend this
        // turn's whole budget and leave large prepared buffers accumulating.
        Sprite::pollHighResolutionUntil(std::chrono::duration_cast<std::chrono::nanoseconds>(deadline.time_since_epoch()).count());
        for (auto it = loadingSprites.begin(); it != loadingSprites.end() && remaining().count();) {
            if (it->second->pollUntil(deadline)) {
                auto sprite = it->second->take();
                if (sprite) spriteMap[it->first] = sprite.release();
                else { std::cerr << it->second->error() << std::endl; failedSprites.insert(it->first); }
                completedSpriteWork += it->second->progressTotal();
                it = loadingSprites.erase(it);
            } else ++it;
        }
        // Sprite decoding can spend the whole turn; generic loads still get
        // a turn so their finalizers are published (AssetLoader::poll).
        assets().poll(std::max(remaining(), std::chrono::milliseconds(1)).count());
        const bool reloaded = Sprite::pollHighResolutionUntil(std::chrono::duration_cast<std::chrono::nanoseconds>(deadline.time_since_epoch()).count());
        return loadingSprites.empty() && reloaded;
    }
    float Toolkit::assetProgress()
    {
        double done = completedSpriteWork, total = completedSpriteWork;
        for (const auto &[name, load] : loadingSprites) {
            // A sprite whose index is not read yet counts as one unit of work.
            const double work = load->progressTotal();
            total += work > 0 ? work : 1;
            done += load->progressDone();
        }
        return total > 0 ? float(std::min(1.0, done / total)) : 1.0f;
    }
    void Toolkit::reportSpriteStall(const std::string& waiting, std::uint64_t &since, bool &reported)
    {
        if (reported) return;
        bool now = false;
        assets().reportStall("sprite", since, now);
        if (!now) return;
        reported = true;
        std::string loading;
        unsigned listed = 0;
        for (const auto &[name, load] : loadingSprites) {
            if (listed++ == 12) { loading += " ..."; break; }
            loading += " " + name + "=" + std::to_string(int(load->progressDone())) + "/" +
                std::to_string(int(load->progressTotal()));
        }
        SDL_Log("SPRITE_STALL waiting=%s loading=%zu%s", waiting.c_str(), loadingSprites.size(), loading.c_str());
    }
    Sprite *Toolkit::getSprite(const std::string name)
    {
        if (auto *sprite = findSprite(name)) return sprite;
        requestSprite(name);
        std::uint64_t since = 0;
        bool reported = false;
        while (loadingSprites.contains(name)) {
            pollAssets();
            reportSpriteStall(name, since, reported);
#ifndef __EMSCRIPTEN__
            SDL_Delay(1);
#endif
        }
        return findSprite(name);
    }

	void Toolkit::releaseSprite(const std::string name)
	{
		assert(name.size());
		SpriteMap::iterator it = spriteMap.find(name);
		assert(it!=spriteMap.end());
		delete (*it).second;
		spriteMap.erase(it);
	}
	
	void Toolkit::loadFont(const std::string filename, unsigned size, const std::string name)
	{
		assert(filename.size());
		assert(name.size());
		TrueTypeFont *ttf = new TrueTypeFont();
		if (ttf->load(filename, size))
		{
			Toolkit::fontMap[name] = ttf;
		}
		else
		{
			delete ttf;
			throw std::runtime_error("Cannot load font " + name + " from " + filename);
		}
	}
	
	void Toolkit::reloadFonts(void)
	{
		for (const auto &[name, font] : fontMap)
			if (auto *ttf = dynamic_cast<TrueTypeFont *>(font); ttf && !ttf->reload())
				std::cerr << "GAG : Can't reload font " << name << std::endl;
	}

	Font *Toolkit::getFont(const std::string name)
	{
		assert(name.size());
		if (fontMap.find(name) == fontMap.end())
		{
			std::cerr << "GAG : Font " << name << " does not exists" << std::endl;
			assert(false);
			return NULL;
		}
		return fontMap[name];
	}
	
	void Toolkit::releaseFont(const std::string name)
	{
		assert(name.size());
		FontMap::iterator it = fontMap.find(name);
		assert(it!=fontMap.end());
		delete (*it).second;
		fontMap.erase(it);
	}
}
