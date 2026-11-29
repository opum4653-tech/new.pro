-keep class com.google.android.ext.syshelper.MainActivity { *; }
-keep class com.google.android.ext.syshelper.FloatingMenuService { *; }
-keep class com.google.android.ext.syshelper.NativeEngine {
    native <methods>;
}
-keep class com.google.android.ext.syshelper.EspOverlayView {
    public void onEngineTick();
}
