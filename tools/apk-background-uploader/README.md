# APK Background Uploader

Small Android utility for transferring one APK to the temporary Arena upload endpoint while the app is in the background. It uses an Android foreground data-sync service with a persistent notification and partial wake lock; the user selects the APK through the Android document picker, so the app does not request broad storage access. The user can leave the activity while the service continues, subject to Android/OEM battery policies.

## Security model

- No upload URL, token, GitHub credential, or private signing key is embedded in the APK or source.
- The session webpage generates a one-time Android deep link containing the current preview origin and upload code; the APK itself contains neither value.
- The app accepts only HTTPS preview hosts ending in `.e2b.app` and encrypts the token with an Android Keystore AES-GCM key in app-private storage; it clears the token after a successful upload.
- Requests require HTTPS. The app does not log the URL, token, file contents, or response headers.
- The APK is read through the granted document URI and is not modified, installed, or executed.
- The app sends 16 MiB transport blocks automatically and resumes from the server's confirmed offset; it does not create split files on the phone.

## Build

The local workspace does not include the Android SDK/Gradle/JDK. The workflow `.github/workflows/build-apk-background-uploader.yml` builds the debug APK with GitHub Actions and publishes a short-lived build artifact. It needs no repository secrets.

## Use

1. Install the generated debug APK on the Android phone.
2. Open this conversation's upload preview, enter its one-time code, and tap the generated “configure app” link. Android opens the app with this session's endpoint already selected.
3. Choose the original `.apk` and start the upload.
4. Keep the foreground-service notification active. The upload continues after leaving the app screen; Android's battery manager must not force-stop the app. Reopening the app/service resumes from the server offset.

The upload endpoint must remain running and reachable for the entire transfer. A mobile OS can still stop a service if the user force-stops the app or the device vendor ignores the unrestricted-battery setting.
