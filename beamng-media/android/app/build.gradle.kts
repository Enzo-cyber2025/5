plugins {
    id("com.android.application")
    id("org.jetbrains.kotlin.android")
}

android {
    namespace = "br.com.beamngmedia.app"
    compileSdk = 34

    defaultConfig {
        applicationId = "br.com.beamngmedia.app"
        // Android 13 (emulador de referência: API 33, 4 GB de RAM)
        minSdk = 26
        targetSdk = 33
        versionCode = 1
        versionName = "1.0.0"
    }

    buildTypes {
        release {
            isMinifyEnabled = false
            // APK release sai SEM assinatura; o CI assina com keystore do projeto
            // (ver .github/workflows/beamng-media-release.yml).
        }
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
    kotlinOptions {
        jvmTarget = "17"
    }
}

dependencies {
    // Android for Cars App Library — NavigationTemplate + Surface do mapa
    // (o "Waze do BeamNG" no Android Auto). Única dependência externa.
    implementation("androidx.car.app:app-projected:1.4.0")
}
