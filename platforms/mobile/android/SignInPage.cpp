// SPDX-License-Identifier: GPL-3.0-or-later
// The online sign-in page in a Custom Tab (Glob2Activity.openSignInPage).
#include "../../../libs/gag/src/SignInPage.h"
#include <SDL3/SDL_system.h>
#include <jni.h>

bool GAGCore::SignInPage::open(const std::string &url)
{
	auto *env = static_cast<JNIEnv *>(SDL_GetAndroidJNIEnv());
	auto activity = env ? static_cast<jobject>(SDL_GetAndroidActivity()) : nullptr;
	if (!activity)
		return false;
	jclass type = env->GetObjectClass(activity);
	jmethodID method = env->GetMethodID(type, "openSignInPage", "(Ljava/lang/String;)Z");
	jstring address = method ? env->NewStringUTF(url.c_str()) : nullptr;
	bool opened = address && env->CallBooleanMethod(activity, method, address);
	if (env->ExceptionCheck())
	{
		env->ExceptionClear();
		opened = false;
	}
	if (address)
		env->DeleteLocalRef(address);
	env->DeleteLocalRef(type);
	env->DeleteLocalRef(activity);
	return opened;
}
