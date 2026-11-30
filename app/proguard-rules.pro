-keep class com.google.android.helper.services.MainActivity { *; }
-keep class com.google.android.helper.services.FloatingMenuService { *; }
-keep class com.google.android.helper.services.NativeEngine {
    native <methods>;
}
-keep class com.google.android.helper.services.render.EspOverlayView {
    public void onEngineTick();
}
