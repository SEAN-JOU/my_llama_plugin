group = "com.example.my_llama_plugin"
version = "1.0-SNAPSHOT"

buildscript {
    val kotlinVersion = "2.2.20"
    repositories {
        google()
        mavenCentral()
    }

    dependencies {
        classpath("com.android.tools.build:gradle:8.11.1")
        classpath("org.jetbrains.kotlin:kotlin-gradle-plugin:$kotlinVersion")
    }
}

allprojects {
    repositories {
        google()
        mavenCentral()
    }
}

plugins {
    id("com.android.library")
    id("kotlin-android")
}

android {
    namespace = "com.example.my_llama_plugin"

    compileSdk = 36
    ndkVersion = "28.2.13676358"

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }

    kotlinOptions {
        jvmTarget = JavaVersion.VERSION_17.toString()
    }

    sourceSets {
        getByName("main") {
            java.srcDirs("src/main/kotlin")
            // Flutter 專案的 rootProject 在 android/ 資料夾，其上層有 pubspec.yaml。
            // 只有偵測到 Flutter 專案時，才把 Flutter bridge 加進 source set；
            // 純 Android 專案不需要也無法引用 Flutter SDK，所以 src/flutter/ 不加入。
            val pubspec = rootProject.projectDir.parentFile?.resolve("pubspec.yaml")
            if (pubspec?.exists() == true) {
                java.srcDirs("src/flutter/kotlin")
            }
        }
        getByName("test") {
            java.srcDirs("src/test/kotlin")
        }
    }

    defaultConfig {
        minSdk = 24
        externalNativeBuild {
            cmake {
                cppFlags("-std=c++17")
                // GPU 後端開關（只影響 arm64；x86_64 模擬器一律只有 CPU）。
                // 可在 App 的 android/gradle.properties 設定，例如關掉 Vulkan 以縮小 APK：
                //   myLlama.vulkan=false
                val openclEnabled = (project.findProperty("myLlama.opencl") ?: "true").toString().toBoolean()
                val vulkanEnabled = (project.findProperty("myLlama.vulkan") ?: "true").toString().toBoolean()
                arguments(
                    "-DMY_LLAMA_OPENCL=${if (openclEnabled) "ON" else "OFF"}",
                    "-DMY_LLAMA_VULKAN=${if (vulkanEnabled) "ON" else "OFF"}",
                )
            }
        }
        ndk {
            abiFilters.add("arm64-v8a") // 絕大多數現代 Android 實機
            abiFilters.add("x86_64")    // 電腦上的 Android 模擬器
        }
    }

    externalNativeBuild {
        cmake {
            // 指定 CMakeLists.txt 的路徑
            path = file("src/main/cpp/CMakeLists.txt")
        }
    }

    packaging {
        jniLibs {
            // 保險：libOpenCL.so 必須用手機本身的版本，絕不能打包進 APK
            excludes += "**/libOpenCL.so"
        }
    }

    testOptions {
        unitTests {
            isIncludeAndroidResources = true
            all {
                it.useJUnitPlatform()

                it.outputs.upToDateWhen { false }

                it.testLogging {
                    events("passed", "skipped", "failed", "standardOut", "standardError")
                    showStandardStreams = true
                }
            }
        }
    }
}

dependencies {
    testImplementation("org.jetbrains.kotlin:kotlin-test")
    testImplementation("org.mockito:mockito-core:5.0.0")
}
