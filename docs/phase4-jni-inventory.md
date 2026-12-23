# Phase 4 JNI inventory - exact method signatures

Generated 2026-12-23 from the user's extracted APK (`axiom_apk/base/classes.dex`)
with `tools/dex_methods.py` (stdlib-only DEX parser; `classes2.dex`/`classes3.dex` do not
define these classes). This is the contract Phase 4 must reproduce - it replaces the
Cordial-era name list in `PROJECT_SPEC.md` section 4, which is marked "re-verify".

Method lines are `name(parameter descriptors)return descriptor` in DEX/JNI form.
`[native]` = implemented by the Android native library (what the fake JavaVM must
register/expose); `[code]`/`[abstract]` = Java-side methods the native code calls back
into (what the fake JavaVM must provide).

Headline findings:

- `NativeGLInterface` is the main native surface: **84 native methods** in this build.
- **Surface and input are NOT on NativeGLInterface** - they are AGDK `GameActivity`
  natives: `initializeNativeCode(String,String,String,AssetManager,byte[],Configuration)J`,
  `onSurfaceCreatedNative(J,Surface)`, `onSurfaceChangedNative(J,Surface,int,int,int)`,
  `onSurfaceRedrawNeededNative(J,Surface)`, `onSurfaceDestroyedNative(J)`,
  `onKeyDownNative(J,KeyEvent)Z`, `onKeyUpNative(J,KeyEvent)Z`,
  `onTouchEventNative(...)Z`, `setInputConnectionNative(J,InputConnection)` - exactly the
  eight names S4 reported missing from the dynamic exports, plus more AGDK natives.
- `NativeGLJavaInterface` is the reverse direction: Java methods the native engine calls
  (game loaded, purchase prompts, keyboard, text box, orientation, ...).
- **Registration is not purely static.** `libroblox.so` exports
  `Java_com_google_androidgamesdk_GameActivity_initializeNativeCode` and
  `JNI_OnLoad`, but **none** of the eight surface/input AGDK natives is a
  `Java_*` export in any of the eight libraries - while their exact method-name
  strings are present in `libroblox.so`. The likely mechanism is
  `RegisterNatives` at runtime, so the Phase 4 fake `JNIEnv` must implement
  `RegisterNatives` (which class/methods gets registered is to be traced on the
  console; UNVERIFIED until then).


## com.roblox.engine.jni.NativeGLInterface

```
class Lcom/roblox/engine/jni/NativeGLInterface; (access 0x1)
  [native  ] enableVRVirtualInput(Z)V
  [native  ] getActiveShaders()[Ljava/lang/String;
  [native  ] getIxpEnrolledExperiments()Ljava/lang/String;
  [native  ] getRolloutFlagsInControl()Ljava/lang/String;
  [native  ] getRolloutFlagsInVariant()Ljava/lang/String;
  [native  ] initMaquettesSDK(Landroid/app/Activity;)V
  [native  ] isColdStartDeeplinkToGame()Z
  [native  ] isVRVirtualInputFlagEnabled()Z
  [native  ] nativeAppBridgeStartLuaAppDM()V
  [native  ] nativeAppBridgeV2DestroyApp()V
  [native  ] nativeAppBridgeV2InitWithParams(Lcom/roblox/engine/jni/autovalue/InitParams;)V
  [native  ] nativeAppBridgeV2LeaveGame()V
  [native  ] nativeAppBridgeV2LeaveGameAfterIdle()V
  [native  ] nativeAppBridgeV2OnLowMemory()V
  [native  ] nativeAppBridgeV2OnLowMemoryForRenderView(I, I)V
  [native  ] nativeAppBridgeV2PauseApp()V
  [native  ] nativeAppBridgeV2PauseGame()V
  [native  ] nativeAppBridgeV2ResumeGameWithPlatformParams(Landroid/view/Surface;, Lcom/roblox/engine/jni/model/PlatformParams;, Landroid/app/Activity;)V
  [native  ] nativeAppBridgeV2ReturnToLuaAppFromExperience()V
  [native  ] nativeAppBridgeV2SendAppEventOnAppReady(Ljava/lang/String;, Ljava/lang/String;, Ljava/lang/String;, Ljava/lang/String;)V
  [native  ] nativeAppBridgeV2SendAppEventOnGameLoaded(Ljava/lang/String;, Ljava/lang/String;, Ljava/lang/String;)V
  [native  ] nativeAppBridgeV2StartAppWithParams(Lcom/roblox/engine/jni/autovalue/StartAppParams;)V
  [native  ] nativeAppBridgeV2StartGameWithParam(Lcom/roblox/engine/jni/autovalue/StartGameParams;)I
  [native  ] nativeAppBridgeV2UpdateSurfaceAppWithPlatformParams(Landroid/view/Surface;, Lcom/roblox/engine/jni/model/PlatformParams;)V
  [native  ] nativeAppBridgeV2UpdateSurfaceGameWithPlatformParams(Landroid/view/Surface;, Lcom/roblox/engine/jni/model/PlatformParams;, Landroid/app/Activity;)V
  [native  ] nativeAppBridgeV2UserDidLogout()V
  [native  ] nativeBroadcastConnection(I, Ljava/lang/String;, Ljava/lang/String;)V
  [native  ] nativeBroadcastEventWithNamespace(Ljava/lang/String;, Ljava/lang/String;, Ljava/lang/String;)V
  [native  ] nativeCallMessagesFromMainThread()V
  [native  ] nativeFetchLmkdProperties(Ljava/lang/String;)V
  [native  ] nativeGameGlobalInit()V
  [native  ] nativeGetTextBoxInfo()Lcom/roblox/engine/jni/model/NativeTextBoxInfo;
  [native  ] nativeHandleBackPressed()V
  [native  ] nativeImageSavedToAlbumFinished(Ljava/lang/String;, Z, Ljava/lang/String;)V
  [native  ] nativeInGamePurchaseFinished(Z, J, Ljava/lang/String;)V
  [native  ] nativeInGamePurchaseFinishedV2(Z, J, Ljava/lang/String;, Ljava/lang/String;)V
  [native  ] nativeInitBenchmarkSettings(Ljava/lang/String;, Ljava/lang/String;, Ljava/lang/String;)I
  [native  ] nativeInitClientSettings(Ljava/lang/String;, Ljava/lang/String;, Ljava/lang/String;)I
  [native  ] nativeInitClientSettingsSigned(Ljava/lang/String;, Ljava/lang/String;, Ljava/lang/String;, Ljava/lang/String;)I
  [native  ] nativeMarketplacePurchaseFinished(Z, Ljava/lang/String;, Ljava/lang/String;)V
  [native  ] nativeOOAPPurchaseFinished(Lcom/roblox/engine/jni/autovalue/OOAPPurchaseFinishedParams;)V
  [native  ] nativeOnExperienceSessionPause()V
  [native  ] nativeOnExperienceSessionResume()V
  [native  ] nativeOnFragmentStart()V
  [native  ] nativeOnFragmentStop()V
  [native  ] nativePassCurrentDisplayRefreshRate(F)V
  [native  ] nativePassDisplayLowPowerMode(Z)V
  [native  ] nativePassKeyEvent(Z, I, I, Z)V
  [native  ] nativePassSupportedRefreshRates([F)V
  [native  ] nativePassText(J, Ljava/lang/String;, Z, I)V
  [native  ] nativePostClientSettingsLoadedInitialization3(Ljava/util/List;)V
  [native  ] nativeReleaseAllRbxEventStreams()V
  [native  ] nativeReleaseFocus(J)V
  [native  ] nativeReportToDiagByCountryCode(Ljava/lang/String;, Ljava/lang/String;, D)V
  [native  ] nativeReturnPressedFromOnScreenKeyboard(J)V
  [native  ] nativeScheduleOnFirstFrame(Ljava/lang/Runnable;)V
  [native  ] nativeSendExtendedAnalytics([B, I)V
  [native  ] nativeSendExtendedAnalyticsJoinData(Ljava/lang/String;)V
  [native  ] nativeSetAppPreviousExitReasons(Ljava/util/List;)V
  [native  ] nativeUpdateAdapterInit()V
  [native  ] nativeUpdateMobileHapticsState(Z, Ljava/lang/String;)V
  [native  ] nativeUserGameSettingsGetReducedMotion()Z
  [native  ] readLocalFlags()Lcom/roblox/engine/jni/model/ClientLocalFlags;
  [native  ] reportBatteryStateChanged(I, I)V
  [native  ] reportBatteryStatus(Lcom/roblox/engine/jni/model/BatteryStatus;)V
  [native  ] reportNetworkStateChanged(I)V
  [native  ] reportNetworkTypeChanged(Ljava/lang/String;)V
  [native  ] reportThermalStateChanged(I)V
  [native  ] screenTimeResume()V
  [native  ] screenTimeStart()V
  [native  ] screenTimeStartByGuac()V
  [native  ] screenTimeStop()V
  [native  ] setIrisJoinTimeEnabled()V
  [native  ] setMobileAdvertisingId(Ljava/lang/String;)V
  [native  ] setTaskSchedulerBackgroundMode(Z, Ljava/lang/String;)V
  [native  ] setVRCameraCFrame(F, F, F)V
  [native  ] setVRWorldRayCFrameFromScreenPosition(I, F, F, I)V
  [native  ] setVirtualVRJoyStickPosition(F, F)V
  [native  ] setWebviewUserAgent(Ljava/lang/String;)V
  [native  ] shouldDisplayOpenGLUnsupportedMessage()Z
  [native  ] syncTextboxTextAndCursorPosition2(Ljava/lang/String;, I)V
  [native  ] takeScreenshot()V
  [native  ] updateAppUISizes(I, I, I, I, I)V
  [native  ] updateKeyboardSize(Z, I, I, I, I)V
```

## com.google.androidgamesdk.GameActivity (AGDK)

```
class Lcom/google/androidgamesdk/GameActivity; (access 0x1)
  [code    ] <init>()V
  [code    ] D(Landroid/view/View;, Landroidx/core/view/WindowInsetsCompat;)Landroidx/core/view/WindowInsetsCompat;
  [code    ] U()Z
  [code    ] V(Landroid/view/MotionEvent;)Z
  [native  ] getDlError()Ljava/lang/String;
  [code    ] getWaterfallInsets()Landroidx/core/graphics/Insets;
  [code    ] getWindowInsets(I)Landroidx/core/graphics/Insets;
  [native  ] initializeNativeCode(Ljava/lang/String;, Ljava/lang/String;, Ljava/lang/String;, Landroid/content/res/AssetManager;, [B, Landroid/content/res/Configuration;)J
  [code    ] onConfigurationChanged(Landroid/content/res/Configuration;)V
  [native  ] onConfigurationChangedNative(J, Landroid/content/res/Configuration;)V
  [native  ] onContentRectChangedNative(J, I, I, I, I)V
  [code    ] onCreate(Landroid/os/Bundle;)V
  [code    ] onDestroy()V
  [native  ] onEditorActionNative(J, I)V
  [code    ] onGlobalLayout()V
  [code    ] onKeyDown(I, Landroid/view/KeyEvent;)Z
  [native  ] onKeyDownNative(J, Landroid/view/KeyEvent;)Z
  [code    ] onKeyUp(I, Landroid/view/KeyEvent;)Z
  [native  ] onKeyUpNative(J, Landroid/view/KeyEvent;)Z
  [code    ] onPause()V
  [native  ] onPauseNative(J)V
  [code    ] onResume()V
  [native  ] onResumeNative(J)V
  [code    ] onSaveInstanceState(Landroid/os/Bundle;)V
  [native  ] onSaveInstanceStateNative(J)[B
  [native  ] onSoftwareKeyboardVisibilityChangedNative(J, Z)V
  [code    ] onStart()V
  [native  ] onStartNative(J)V
  [code    ] onStop()V
  [native  ] onStopNative(J)V
  [native  ] onSurfaceChangedNative(J, Landroid/view/Surface;, I, I, I)V
  [native  ] onSurfaceCreatedNative(J, Landroid/view/Surface;)V
  [native  ] onSurfaceDestroyedNative(J)V
  [native  ] onSurfaceRedrawNeededNative(J, Landroid/view/Surface;)V
  [native  ] onTextInputEventNative(J, Lcom/google/androidgamesdk/gametextinput/State;)V
  [native  ] onTouchEventNative(J, Landroid/view/MotionEvent;, I, I, I, I, I, J, J, I, I, I, I, I, I, F, F)Z
  [code    ] onTrimMemory(I)V
  [native  ] onTrimMemoryNative(J, I)V
  [code    ] onWindowFocusChanged(Z)V
  [native  ] onWindowFocusChangedNative(J, Z)V
  [native  ] onWindowInsetsChangedNative(J)V
  [code    ] setImeEditorInfo(Landroid/view/inputmethod/EditorInfo;)V
  [code    ] setImeEditorInfoFields(I, I, I)V
  [native  ] setInputConnectionNative(J, Lcom/google/androidgamesdk/gametextinput/InputConnection;)V
  [code    ] setWindowFlags(I, I)V
  [code    ] surfaceChanged(Landroid/view/SurfaceHolder;, I, I, I)V
  [code    ] surfaceCreated(Landroid/view/SurfaceHolder;)V
  [code    ] surfaceDestroyed(Landroid/view/SurfaceHolder;)V
  [code    ] surfaceRedrawNeeded(Landroid/view/SurfaceHolder;)V
  [native  ] terminateNativeCode(J)V
class Lyd/a; (access 0x11)
  [code    ] <init>(Lcom/google/androidgamesdk/GameActivity;)V
class Lyd/b; (access 0x11)
  [code    ] <init>(Lcom/google/androidgamesdk/GameActivity;)V
class Lyd/c; (access 0x11)
  [code    ] <init>(Lcom/google/androidgamesdk/GameActivity;)V
class Lph/s; (access 0x11)
  [code    ] a(Landroid/content/Context;, Lcom/roblox/client/startup/MainGameActivity;)Lph/h;
class Lcom/roblox/client/startup/MainGameActivity; (access 0x11)
  [code    ] <clinit>()V
  [code    ] <init>()V
  [code    ] getAppUpgradeKey()Ljava/lang/String;
  [native  ] nativeAppBridgeSetInitParams(Lcom/roblox/engine/jni/autovalue/InitParams;)V
  [native  ] nativeEnableVersionBFlagCache(Z)V
  [native  ] nativeRetryInit()V
  [native  ] nativeSetAssetPath(Ljava/lang/String;)V
  [code    ] I()V
  [code    ] J()Log/e0;
  [code    ] W()V
  [code    ] X(Landroid/content/Intent;, Ljava/lang/String;, Z)V
  [code    ] Y()V
  [code    ] attachBaseContext(Landroid/content/Context;)V
  [code    ] bootstrapTheApp()V
  [code    ] finish()V
  [code    ] g()V
  [code    ] getNativeHelper()Lcom/roblox/client/startup/NativeHelper;
  [code    ] l(I)V
  [code    ] o(Ljava/lang/String;)V
  [code    ] onActivityResult(I, I, Landroid/content/Intent;)V
  [code    ] onConfigurationChanged(Landroid/content/res/Configuration;)V
  [code    ] onCreate(Landroid/os/Bundle;)V
  [code    ] onDestroy()V
  [code    ] onKeyDown(I, Landroid/view/KeyEvent;)Z
  [code    ] onKeyUp(I, Landroid/view/KeyEvent;)Z
  [code    ] onNewIntent(Landroid/content/Intent;)V
  [code    ] onPause()V
  [code    ] onRequestPermissionsResult(I, [Ljava/lang/String;, [I)V
  [code    ] onResume()V
  [code    ] onStart()V
  [code    ] openWebActivity(Ljava/lang/String;, Ljava/lang/String;)V
  [code    ] promptNativePurchase(J, Ljava/lang/String;)V
  [code    ] promptNativePurchaseWithContext(J, Ljava/lang/String;, Lcom/roblox/engine/jni/autovalue/NativePurchaseContext;)V
  [code    ] promptNativePurchaseWithPayload(J, Ljava/lang/String;, Ljava/lang/String;)V
  [code    ] promptNativePurchaseWithPaymentSessionId(J, Ljava/lang/String;, Ljava/lang/String;)V
  [code    ] requestOrientationAsDefault()V
  [code    ] showLeaveAppPrompt()V
  [code    ] surfaceCreated(Landroid/view/SurfaceHolder;)V
  [code    ] surfaceDestroyed(Landroid/view/SurfaceHolder;)V
  [code    ] syncCookiesFromEngine()V
  [code    ] x()Landroid/app/Activity;
  [code    ] z()V
class Lcom/roblox/client/startup/MainGameActivity$Companion; (access 0x11)
  [code    ] a()Ljava/lang/String;
  [code    ] getAppUpgradeKey()Ljava/lang/String;
class Loj/l0; (access 0x11)
  [code    ] <init>(Landroid/content/Context;, Lcom/roblox/client/startup/MainGameActivity;)V
class Lcom/roblox/client/startup/NativeHelper; (access 0x11)
  [code    ] <init>(Lcom/roblox/client/startup/MainGameActivity;, Lcf/y;, Lpg/b;, Lkotlin/collections/d0;)V
class Loj/j0; (access 0x1011)
  [code    ] <init>(Lcom/roblox/client/startup/MainGameActivity;, I)V
class Loj/k0; (access 0x1011)
  [code    ] <init>(Lcom/roblox/client/startup/MainGameActivity;, I)V
```

## com.roblox.engine.jni.NativeGLJavaInterface (Java callbacks the native side calls)

```
class Lcom/roblox/engine/jni/NativeGLJavaInterface$OnAppShellReloadNeededListener; (access 0x601)
  [abstract] m()V
class Lcom/roblox/engine/jni/NativeGLJavaInterface$WebViewUserAgentGetter; (access 0x601)
  [abstract] G()V
class Lcom/roblox/engine/jni/NativeGLJavaInterface$MobileAdvertisingIdGetter; (access 0x601)
  [abstract] i()V
class Lcom/roblox/engine/jni/NativeGLJavaInterface; (access 0x1)
  [code    ] <clinit>()V
  [code    ] <init>()V
  [code    ] exitGameWithError(I)V
  [code    ] gameDidLeave()V
  [code    ] gameLoadedCallback(J)V
  [code    ] getDeviceStaticParams()Lcom/roblox/engine/jni/model/DeviceStaticParams;
  [code    ] getImplementation()Lcom/roblox/engine/jni/EngineJavaCallback2;
  [code    ] getMobileAdvertisingId()V
  [code    ] getWebViewUserAgent()V
  [code    ] hideKeyboard()V
  [code    ] listenToMotionEvents(Ljava/lang/String;)V
  [code    ] onAppBridgeNotification(Ljava/lang/String;, Ljava/lang/String;)V
  [code    ] onAppShellReloadNeeded()V
  [code    ] onDataModelNotificationCallback(Ljava/lang/String;, Ljava/lang/String;)V
  [code    ] onExtendedAnalyticsRecvCallback([B, I)V
  [code    ] onLuaTextBoxChangedCallback(Ljava/lang/String;)V
  [code    ] onLuaTextBoxPropertyChangedCallback()V
  [code    ] onVrSessionStateUpdate(I)V
  [code    ] openNativeOverlay(Ljava/lang/String;, Ljava/lang/String;)V
  [code    ] promptNativePurchase(J, Ljava/lang/String;)V
  [code    ] promptNativePurchase(J, Ljava/lang/String;, Ljava/lang/String;)V
  [code    ] promptNativePurchaseWithContext(J, Ljava/lang/String;, Lcom/roblox/engine/jni/autovalue/NativePurchaseContext;)V
  [code    ] promptNativePurchaseWithPayload(J, Ljava/lang/String;, Ljava/lang/String;)V
  [code    ] promptNativePurchaseWithPaymentSessionId(J, Ljava/lang/String;, Ljava/lang/String;)V
  [code    ] promptNativePurchaseWithPaymentSessionId(J, Ljava/lang/String;, Ljava/lang/String;, Ljava/lang/String;)V
  [code    ] replaceImplementation(Ljava/lang/Class;, Lcom/roblox/engine/jni/EngineJavaCallback2;)V
  [code    ] saveImageToAlbum(Ljava/lang/String;)V
  [code    ] screenOrientationChanged(I)V
  [code    ] setAppBridgeNotificationListener(Lcom/roblox/engine/jni/OnAppBridgeNotificationListener;)V
  [code    ] setAppShellReloadNeededListener(Lcom/roblox/engine/jni/NativeGLJavaInterface$OnAppShellReloadNeededListener;)V
  [code    ] setDeviceStaticParams(Lcom/roblox/engine/jni/model/DeviceStaticParams;)V
  [code    ] setExitImplementation(Lcom/roblox/engine/jni/EngineExitJavaCallback2;)V
  [code    ] setExtendedAnalyticsImplementation(Lcom/roblox/engine/jni/NativeGLJavaInterface$IExtendedAnalyticsInterface;)V
  [code    ] setImplementation(Lcom/roblox/engine/jni/EngineJavaCallback2;)V
  [code    ] setMobileAdvertisingIdGetter(Lcom/roblox/engine/jni/NativeGLJavaInterface$MobileAdvertisingIdGetter;)V
  [code    ] setWebviewUserAgentGetter(Lcom/roblox/engine/jni/NativeGLJavaInterface$WebViewUserAgentGetter;)V
  [code    ] showKeyboard(J, Z, [B, Lcom/roblox/engine/jni/model/NativeTextBoxInfo;)V
```

## com.roblox.engine.jni.NativeInputInterface

```
class Lcom/roblox/engine/jni/NativeInputInterface; (access 0x1)
  [native  ] nativeGamepadAxisEvent(I, I, F, F, F)V
  [native  ] nativeGamepadButtonEvent(I, I, I)V
  [native  ] nativeGamepadConnectEventWithGamepadType(I, I)V
  [native  ] nativeGamepadDisconnectEvent(I)V
  [native  ] nativeGetMainWindowIsMouseLockedCenter()Z
  [native  ] nativePassAccelerometerChange(F, F, F)V
  [native  ] nativePassGamepadSensorChange(I, Z, F, F, F, J)V
  [native  ] nativePassGravityChange(F, F, F)V
  [native  ] nativePassGyroscopeChange(F, F, F, F, F, F, F)V
  [native  ] nativePassInput(I, F, F, I, I, I)V
  [native  ] nativePassInputBatch([I, [F, I, I, I, I)V
  [native  ] nativePassLongPressGesture(I, F, F)V
  [native  ] nativePassMouseButton(F, F, Z, I)V
  [native  ] nativePassMouseMove(F, F, F, F)V
  [native  ] nativePassMousePan(F, F, F, F)V
  [native  ] nativePassMousePinch(F, F, F)V
  [native  ] nativePassMouseWheel(F, F, F)V
  [native  ] nativePassPanGestureMultitouch(I, [F, F, F, F, F)V
  [native  ] nativePassPanGestureWithVelocity(I, F, F, F, F, F, F)V
  [native  ] nativePassPinchGesture(I, F, F, F, F, F, F)V
  [native  ] nativePassRotateGesture(I, F, F, F, F, F, F)V
  [native  ] nativePassRotationRateChange(F, F, F, J)V
  [native  ] nativePassSwipeGesture(I, F, F)V
  [native  ] nativePassTapGesture(F, F)V
  [native  ] nativePassTotalAccelerationChange(F, F, F, J)V
  [native  ] nativePassTouchEndVelocity(I, F, F)V
  [native  ] nativeSetAccelerometerEnabled(Z)V
  [native  ] nativeSetGamepadMotionSensorSupported(I, Z, Z)V
  [native  ] nativeSetGamepadSupportedKeyWithGamepadType(I, I, Z, I)V
  [native  ] nativeSetGamepadSupportedMotionWithGamepadType(I, I, I, Z, I)V
  [native  ] nativeSetGyroscopeEnabled(Z)V
  [native  ] nativeSetTVRemoteSupportedKey(I, I, Z)V
  [native  ] nativeSignalGameStreamingResolutionReady()V
  [native  ] nativeTVRemoteButtonEvent(I, I, I)V
  [native  ] nativeTVRemoteConnectEvent(I)V
  [native  ] nativeTVRemoteDisconnectEvent(I)V
  [native  ] nativeUpdateScreenOrientation(I)V
  [native  ] nativeUpdateScreenOrientationAndRotation(I, I)V
```

## com.roblox.engine.jni.NativeSettingsInterface

```
class Lcom/roblox/engine/jni/NativeSettingsInterface; (access 0x1)
  [native  ] getInteractiveAssertsEnabled()Z
  [native  ] getRunningArchitecture()I
  [native  ] nativeCPUSupportsNEON()Z
  [native  ] nativeConfigureDevRpc(Ljava/lang/String;, Ljava/lang/String;)V
  [native  ] nativeGetCookiesForDomain(Ljava/lang/String;)Ljava/lang/String;
  [native  ] nativeGetCookiesInNetscapeFormat(Ljava/lang/String;)Ljava/lang/String;
  [native  ] nativeGetCpuFamilyAndFeatures()Ljava/lang/String;
  [native  ] nativeGetDevRpcConfiguration()Ljava/lang/String;
  [native  ] nativeInitAppCrashpadReporter(Lcom/roblox/engine/jni/model/NativeInitCrashpadParams;)Z
  [native  ] nativeInitCrashpad(Lcom/roblox/engine/jni/model/NativeInitCrashpadParams;)Z
  [native  ] nativeInitFastLog()V
  [native  ] nativeIsDevRpcEnabled()Z
  [native  ] nativeIsLuaLoginEnabled()Z
  [native  ] nativeOverrideChannelPlatformName(Ljava/lang/String;)V
  [native  ] nativeOverrideChannelPlatformName2(Ljava/lang/String;)V
  [native  ] nativeParseRandomChannelSelection(Ljava/lang/String;)Lcom/roblox/engine/jni/model/ChannelRecord;
  [native  ] nativeRunCrashpadHandler([Ljava/lang/String;)I
  [native  ] nativeSetBaseDataDirectories(Ljava/lang/String;, Ljava/lang/String;)V
  [native  ] nativeSetBaseUrl(Ljava/lang/String;, Ljava/lang/String;)V
  [native  ] nativeSetCacheDirectory(Ljava/lang/String;)V
  [native  ] nativeSetDefaultAppPolicyFile(Ljava/lang/String;)V
  [native  ] nativeSetDeviceInfo(Lcom/roblox/engine/jni/model/DeviceParams;)V
  [native  ] nativeSetExceptionReasonFilename(Ljava/lang/String;)V
  [native  ] nativeSetExternalDirectory(Ljava/lang/String;)V
  [native  ] nativeSetFilesDirectory(Ljava/lang/String;)V
  [native  ] nativeSetHttpClientProxy(Ljava/lang/String;, J)V
  [native  ] nativeSetMultipleCookies(Ljava/lang/String;, Ljava/lang/String;)V
  [native  ] nativeSetPlatformHeadersWithIdfa(Ljava/lang/String;, Ljava/lang/String;, Ljava/lang/String;)V
  [native  ] nativeSetPreferencesFile(Ljava/lang/String;)V
  [native  ] nativeSetRobloxChannel(Ljava/lang/String;)V
  [native  ] nativeSetRobloxVersion(Ljava/lang/String;)V
  [native  ] nativeSetUserId(Ljava/lang/String;)V
```
