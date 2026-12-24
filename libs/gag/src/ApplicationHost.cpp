// SPDX-License-Identifier: GPL-3.0-or-later
#include <ApplicationHost.h>
#include "ThreadSupport.h"
#if defined(__APPLE__) || defined(__ANDROID__)
#include "SignInPage.h"
#endif
#include <EventQueue.h>
#include <BrowserTextInput.h>
#include <GraphicContext.h>
#include <SDL3/SDL.h>
#include <algorithm>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <atomic>
#include <thread>
#include <utility>
#ifdef HAVE_CONFIG_H
#include <glob2/BuildConfig.h>
#endif
#ifdef GLOB2_MOBILE
#include "../../../platforms/mobile/Documents.h"
#include <Toolkit.h>
#include <StringTable.h>
#endif

namespace GAGCore::ApplicationHost
{
namespace { std::atomic<unsigned> nativeDialogs{0}; }
bool nativeDialogOpen() { return nativeDialogs.load() != 0; }
bool exportFilePath(const std::string &path)
{
#ifdef GLOB2_MOBILE
	return MobileDocuments::platformExportPath(path, Toolkit::getStringTable()->getString("[export failed]"));
#else
	auto source = new std::string(path);
	++nativeDialogs;
	SDL_ShowSaveFileDialog([](void *opaque,const char *const *files,int)
	{
		--nativeDialogs;
		std::unique_ptr<std::string> source(static_cast<std::string *>(opaque));
		if (!files || !files[0]) return;
		std::thread([source = *source, destination = std::string(files[0])]
		{
			GAGCore::ThreadSupport::setCurrentThreadRole(GAGCore::ThreadSupport::ThreadRole::Worker);
			try { std::filesystem::copy_file(std::filesystem::u8path(source),std::filesystem::u8path(destination),std::filesystem::copy_options::overwrite_existing); }
			catch (const std::exception &e) { SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,"Export: %s",e.what()); }
		}).detach();
	}, source, nullptr, nullptr, 0, path.c_str());
	return true;
#endif
}
void run(std::unique_ptr<Loop> loop, std::function<void()> complete)
{
	for (;;)
	{
		GAGCore::EventQueue events;
		SDL_Event event;
		while (GraphicContext::pollEvent(&event))
			events.push_back(event);
		if (!loop->frame(SDL_GetTicks(), events.events()))
			break;
		wait(loop->delay(SDL_GetTicks()));
	}
	loop.reset();
	complete();
}

void wait(std::uint32_t milliseconds)
{
	if (milliseconds)
		SDL_Delay(milliseconds);
}
void initializeOpenGLContext() {}
bool prepareOpenGLMipmaps(unsigned, const void*, int, int) { return false; }
bool heapNearlyFull() { return false; }
bool takeVisibilityChange(bool &)
{
	return false;
}
bool presentationMetrics(ViewportMetrics&,InputCapabilities&) { return false; }
bool takeViewportSize(int &, int &)
{
	return false;
}
#ifdef GLOB2_MOBILE
bool canImportFiles() { return true; }
std::unique_ptr<FileSelection> selectFile(const std::string &extension) { return MobileDocuments::select(extension); }
bool canExportFiles() { return true; }
bool exportFile(const std::string &name, const std::vector<unsigned char> &bytes) {
    return MobileDocuments::exportFile(name, bytes, Toolkit::getStringTable()->getString("[export failed]"));
}
#else
namespace
{
struct DesktopSelectionState
{
	std::mutex mutex;
	FileSelectionState state = FileSelectionState::Pending;
	SelectedFile file;
	std::string extension;
	SDL_DialogFileFilter filter{};
};
class DesktopSelection : public FileSelection
{
	std::shared_ptr<DesktopSelectionState> shared = std::make_shared<DesktopSelectionState>();

  public:
	explicit DesktopSelection(const std::string &extension)
	{
		auto *lifetime = new std::shared_ptr<DesktopSelectionState>(shared);
		shared->extension = extension;
		shared->filter = {"Selected files", shared->extension.c_str()};
		++nativeDialogs;
		SDL_ShowOpenFileDialog(
			[](void *opaque, const char *const *files, int)
			{
				--nativeDialogs;
				std::unique_ptr<std::shared_ptr<DesktopSelectionState>> lifetime(
					static_cast<std::shared_ptr<DesktopSelectionState> *>(opaque));
				auto &s = **lifetime;
				std::lock_guard lock(s.mutex);
				s.state = FileSelectionState::Failed;
				if (!files)
					return;
				if (!files[0])
				{
					s.state = FileSelectionState::Cancelled;
					return;
				}
				try
				{
					std::filesystem::path path =
						std::filesystem::absolute(std::filesystem::u8path(files[0]));
					std::ifstream input(path, std::ios::binary);
					if (!input)
						return;
					SelectedFile selected;
					const auto name = path.filename().u8string(), location = path.u8string();
					selected.name.assign(name.begin(), name.end());
					selected.externalPath.assign(location.begin(), location.end());
					char bytes[8192];
					while (input.read(bytes, sizeof(bytes)) || input.gcount())
					{
						if (selected.bytes.size() + input.gcount() > 64 * 1024 * 1024)
							return;
						selected.bytes.insert(selected.bytes.end(), bytes, bytes + input.gcount());
					}
					if (!input.eof())
						return;
					s.file = std::move(selected);
					s.state = FileSelectionState::Selected;
				}
				catch (...)
				{
					s.state = FileSelectionState::Failed;
				}
			},
			lifetime, nullptr, &shared->filter, 1, nullptr, false);
	}
	FileSelectionState state() const override
	{
		std::lock_guard lock(shared->mutex);
		return shared->state;
	}
	SelectedFile takeFile() override
	{
		std::lock_guard lock(shared->mutex);
		return std::move(shared->file);
	}
};
} // namespace
bool canImportFiles()
{
	return true;
}
std::unique_ptr<FileSelection> selectFile(const std::string &extension)
{
	return std::make_unique<DesktopSelection>(extension);
}
bool canExportFiles()
{
	return false;
}
bool exportFile(const std::string &, const std::vector<unsigned char> &)
{
	return false;
}
#endif
bool storageRestoreFailed() { return false; }
// Native and mobile builds ship every data file with the application.
bool assetPackageReady(const char *) { return true; }
void requestAssetPackage(const char *) {}
std::vector<std::string> takeInstalledAssetPackages() { return {}; }

namespace
{
class NativePersistence : public Persistence
{
	PersistenceState state() const override { return PersistenceState::Succeeded; }
};
} // namespace
std::unique_ptr<Persistence> persistStorage()
{
	return std::make_unique<NativePersistence>();
}
namespace { std::atomic<bool> linksAllowed{true}; }
void setExternalLinksAllowed(bool allowed) { linksAllowed = allowed; }
bool externalLinksAllowed() { return linksAllowed; }
namespace { std::atomic<bool> fullscreenAllowed{true}; }
void setFullscreenControlAllowed(bool allowed) { fullscreenAllowed = allowed; }
bool fullscreenControlAllowed() { return fullscreenAllowed; }
std::string portalDescription()
{
	const char *value = SDL_getenv("GLOB2_PORTAL");
	return value ? value : "";
}
// Only browser portal packages show ads.
bool matchBreak(MatchBreak) { return false; }
bool hostHeld() { return false; }
bool openUrl(const std::string &url, UrlPurpose purpose)
{
	if (url.rfind("https://", 0) != 0 && url.rfind("http://", 0) != 0)
		return false;
	if (purpose == UrlPurpose::Link && !externalLinksAllowed())
		return false;
#if defined(__APPLE__) || defined(__ANDROID__)
	// The page's last step then opens glob2://signed-in, which ends the session
	// (Apple) or brings the game back (Android).
	if (purpose == UrlPurpose::SignIn &&
		SignInPage::open(url + (url.find('?') == std::string::npos ? '?' : '&') + "return=app"))
		return true;
#endif
	return SDL_OpenURL(url.c_str());
}
void prepareUrlWindow() {}
void signInFinished()
{
	SDL_RunOnMainThread([](void *)
	{
#ifdef __APPLE__
		SignInPage::close();
#endif
#ifndef GLOB2_MOBILE
		int count = 0;
		SDL_Window **windows = SDL_GetWindows(&count);
		SDL_Window *window = windows && count > 0 ? windows[0] : nullptr;
		SDL_free(windows);
		if (!window || (SDL_GetWindowFlags(window) & SDL_WINDOW_INPUT_FOCUS))
			return;
		// Exclusive fullscreen minimizes when the browser takes the focus.
		if (SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED)
			SDL_RestoreWindow(window);
		// Windows otherwise only lets the foreground program do this.
		SDL_SetHint(SDL_HINT_FORCE_RAISEWINDOW, "1");
		SDL_RaiseWindow(window);
		SDL_ResetHint(SDL_HINT_FORCE_RAISEWINDOW);
		// A desktop that still refuses marks the game in its taskbar instead.
		if (!(SDL_GetWindowFlags(window) & SDL_WINDOW_INPUT_FOCUS))
			SDL_FlashWindow(window, SDL_FLASH_UNTIL_FOCUSED);
#endif
	}, nullptr, false);
}
std::string fileUrl(const std::string &path)
{
	std::string normalized = path;
	std::replace(normalized.begin(), normalized.end(), '\\', '/');
	if (normalized.empty() || normalized.front() != '/')
		normalized.insert(normalized.begin(), '/');
	static const char hex[] = "0123456789ABCDEF";
	std::string url = "file://";
	for (unsigned char c : normalized)
	{
		if (std::isalnum(c) || std::strchr("/-._~:", c))
			url += char(c);
		else
		{
			url += '%';
			url += hex[c >> 4];
			url += hex[c & 15];
		}
	}
	return url;
}
bool canOpenFolder()
{
#ifdef GLOB2_MOBILE
	return false;
#else
	return true;
#endif
}
bool openFolder(const std::string &path)
{
	if (!canOpenFolder() || path.empty())
		return false;
	std::error_code error;
	std::filesystem::create_directories(std::filesystem::u8path(path), error);
	return SDL_OpenURL(fileUrl(path).c_str());
}
bool copyText(const std::string &text)
{
	return SDL_SetClipboardText(text.c_str());
}
void importChanged(const char *) {}
namespace
{
std::function<void(const char *)> &screenObserver()
{
	static std::function<void(const char *)> observer;
	return observer;
}
}
void setScreenObserver(std::function<void(const char *)> observer)
{
	screenObserver() = std::move(observer);
}
void screenChanged(const char *name) {
#ifdef GLOB2_MOBILE
    SDL_Log("Glob2 screen ready: %s", name);
#else
    if (screenObserver())
        screenObserver()(name);
#endif
}
void simulationAdvanced(std::uint32_t) {}
void matchFrame(bool) {}
void overviewDrawn(bool, bool) {}
void hudDrawn(const char *, const char *) {}
void roomReady(bool) {}
void customGameReady(bool) {}
void studioGenerated(const std::string &) {}
bool studioWatchRequested() { return false; }
void studioProgress(std::uint32_t, bool, bool, const std::string &, bool, bool) {}
void studioError(const std::string &) {}
void controlsChanged(const void *, const char *) {}
bool controlsObserved() { return false; }
void exited(int) {}
} // namespace GAGCore::ApplicationHost

namespace GAGCore {
void forgetBrowserTextInput(const void*) {}
void focusBrowserTextInput(const void*) {}
bool hasBrowserTextInput(const void*) { return false; }
void beginBrowserTextFrame() {}
void endBrowserTextFrame() {}
void browserTextInput(const void* owner,SDL_Rect rect,int width,int height,const std::string& value,
    bool password,size_t maximum,BrowserTextChange changed,const SDL_Rect* clip,bool selectAll) {
    browserTextInput(owner,rect,width,height,value,password,maximum,std::move(changed),clip,selectAll,0);
}
void browserTextInput(const void*,SDL_Rect,int,int,const std::string&,bool,size_t,BrowserTextChange,const SDL_Rect*,bool,size_t) {}
}
