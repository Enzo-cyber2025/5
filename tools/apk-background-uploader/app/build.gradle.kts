plugins {
    id("com.android.application")
}

android {
    namespace = "com.arena.apkuploader"
    compileSdk = 35

    defaultConfig {
        applicationId = "com.arena.apkuploader"
        minSdk = 26
        targetSdk = 34
        versionCode = 1
        versionName = "1.0.0"
    }

    buildTypes {
        debug {
            applicationIdSuffix = ".debug"
            versionNameSuffix = "-debug"
        }
        release {
            isMinifyEnabled = false
        }
    }
}
