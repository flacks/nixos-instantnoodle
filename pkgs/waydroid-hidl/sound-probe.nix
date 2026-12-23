# Only for the standalone Android shell comparison. No APK or playback.
{
  androidenv,
  jdk_headless,
  runCommand,
}:
let
  sdk =
    ((androidenv.override { licenseAccepted = true; }).composeAndroidPackages {
      platformVersions = [ "33" ];
      buildToolsVersions = [ "35.0.0" ];
      includeCmake = false;
      includeNDK = false;
    }).androidsdk;
  root = "${sdk}/libexec/android-sdk";
  jar = "${root}/platforms/android-33/android.jar";
in
runCommand "waydroid-sound-probe"
  {
    nativeBuildInputs = [ jdk_headless ];
    allowedReferences = [ ];
  }
  ''
    mkdir classes "$out"
    cp ${./SoundProbe.java} SoundProbe.java
    javac -source 8 -target 8 -Xlint:-options -classpath ${jar} -d classes SoundProbe.java
    java -cp ${root}/build-tools/35.0.0/lib/d8.jar com.android.tools.r8.D8 \
      --min-api 33 --lib ${jar} --output "$out" classes/*.class
    test -s "$out/classes.dex"
  ''
