// SPDX-License-Identifier: GPL-3.0-or-later
//
// The online sign-in page on macOS and iOS, in an ASWebAuthenticationSession: a
// browser window of the system's that shares the player's sign-ins and closes
// when the page goes to glob2://signed-in. The result itself arrives over the
// game's own socket, so the callback URL is ignored. Compiled with ARC.
#include "SignInPage.h"
#include <SDL3/SDL_misc.h>
#import <AuthenticationServices/AuthenticationServices.h>
#include <TargetConditionals.h>
#if TARGET_OS_IPHONE
#import <UIKit/UIKit.h>
#else
#import <AppKit/AppKit.h>
#endif
#if !__has_feature(objc_arc)
#error AppleSignInPage.mm needs -fobjc-arc
#endif

@interface Glob2SignInPresenter : NSObject <ASWebAuthenticationPresentationContextProviding>
@end
@implementation Glob2SignInPresenter
- (ASPresentationAnchor)presentationAnchorForWebAuthenticationSession:(ASWebAuthenticationSession *)session
{
	(void)session;
#if TARGET_OS_IPHONE
	UIWindow *first = nil;
	for (UIScene *scene in UIApplication.sharedApplication.connectedScenes)
	{
		if (![scene isKindOfClass:UIWindowScene.class])
			continue;
		for (UIWindow *window in ((UIWindowScene *)scene).windows)
		{
			if (window.isKeyWindow)
				return window;
			if (!first)
				first = window;
		}
	}
	return first ?: [UIWindow new];
#else
	return NSApp.keyWindow ?: NSApp.mainWindow ?: NSApp.windows.firstObject ?: [NSWindow new];
#endif
}
@end

namespace GAGCore::SignInPage
{
namespace
{
// Main thread only.
ASWebAuthenticationSession *session = nil;
Glob2SignInPresenter *presenter = nil;
unsigned generation = 0;
} // namespace

bool open(const std::string &url)
{
	NSURL *address = [NSURL URLWithString:@(url.c_str())];
	if (!address || !NSThread.isMainThread)
		return false;
	close();
	const unsigned opened = generation;
	void (^done)(NSURL *, NSError *) = ^(NSURL *, NSError *error) {
		dispatch_async(dispatch_get_main_queue(), ^{
			if (opened != generation)
				return;
			session = nil;
			// Closing the window leaves the game waiting, with its "Open page
			// again" button. Any other error means it never showed the page.
			if (error && !([error.domain isEqualToString:ASWebAuthenticationSessionErrorDomain] &&
						   error.code == ASWebAuthenticationSessionErrorCodeCanceledLogin))
				SDL_OpenURL(url.c_str());
		});
	};
	if (@available(macOS 14.4, iOS 17.4, *))
		session = [[ASWebAuthenticationSession alloc]
				  initWithURL:address
					 callback:[ASWebAuthenticationSessionCallback callbackWithCustomScheme:@"glob2"]
			completionHandler:done];
	else
	{
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
		session = [[ASWebAuthenticationSession alloc] initWithURL:address callbackURLScheme:@"glob2" completionHandler:done];
#pragma clang diagnostic pop
	}
	if (!presenter)
		presenter = [Glob2SignInPresenter new];
	session.presentationContextProvider = presenter;
	if ([session start])
		return true;
	++generation;
	session = nil;
	return false;
}

void close()
{
	++generation;
	[session cancel];
	session = nil;
}
} // namespace GAGCore::SignInPage
