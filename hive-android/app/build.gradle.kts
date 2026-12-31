plugins {
    id("com.android.application")
    id("org.jetbrains.kotlin.android")
}

android {
    namespace = "com.hivemind.voice"
    compileSdk = 35

    defaultConfig {
        applicationId = "com.hivemind.voice"
        minSdk = 26
        targetSdk = 35
        versionCode = 9
        testInstrumentationRunner = "com.hivemind.voice.KokoroSmokeTest"
        versionName = "1.5.10"

        externalNativeBuild {
            cmake {
                cppFlags += " -std=c++17"
            }
        }
        // x86_64: Waydroid/emulator; arm64-v8a: phones. (sherpa-onnx
        // native libs are vendored for these two ABIs only.)
        ndk { abiFilters += listOf("arm64-v8a", "x86_64") }
    }

    androidResources {
        // 225MB of ggml model .bin files don't compress — skip the attempt.
        noCompress += listOf("bin")
    }

    buildTypes {
        release {
            isMinifyEnabled = false
        }
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
    kotlinOptions { jvmTarget = "17" }

    externalNativeBuild {
        cmake {
            path = file("src/main/cpp/CMakeLists.txt")
            version = "3.22.1"
        }
    }
}

dependencies {
    implementation("androidx.core:core:1.15.0")
    testImplementation("junit:junit:4.13.2")
    implementation("org.jetbrains.kotlin:kotlin-stdlib:2.1.21")
}
