# Trakt and Simkl setup for Nuvio Cinema

This independent fork needs its own application registrations. The release contains no shared client IDs or client secrets. Your Nuvio sign-in is separate and stays available without these registrations.

## Cost

As checked on November 8, 2026, Trakt Standard API access is free and does not require VIP. Trakt requires a verified GitHub account for developer access. Simkl allows three unverified applications on its free plan. Paid plans are optional for higher limits and service features; this fork does not charge for linking.

Official policies: https://developer.trakt.tv/docs/api-use-policy and https://api.simkl.org/api-reference/auth . Service policies can change.

## 1. Register your applications

Trakt: open https://app.trakt.tv/oauth/applications and register your own independent Nuvio Cinema build. Follow the current portal requirements, including developer-account verification. Cinema uses device-code authorization on Windows. Copy the public client ID and your application's registered redirect URI. The redirect is also supplied when refreshing tokens; it must match the registration. If the portal requires an HTTPS website/redirect, use an address you control. Do not reuse the official Nuvio application's credentials. Do not add a client secret to Cinema.

Simkl: open https://simkl.com/settings/developer/ and create an AUTH V2 **desktop** application. Register this exact redirect URI, including the port and path, with no trailing slash:

    http://127.0.0.1:47623/oauth/simkl

Enable the `media:read` and `media:write` scopes needed for reading your library and syncing watched state/scrobbles. Copy the public client ID. This desktop client uses PKCE and does not need a client secret. Current Simkl V2 instructions: https://api.simkl.org/authentication and https://api.simkl.org/api-reference/oauth2-authorization-code .

## 2. Fill the local setup file

In Cinema, open Settings → Services → Tracking, then **Open setup folder**. This creates `tracking-clients.properties` if it does not exist. The card displays its exact location. Normally it is `%APPDATA%\NuvioCinema\tracking-clients.properties`.

Edit it with a text editor:

```properties
TRAKT_CLIENT_ID=your-public-client-id
TRAKT_REDIRECT_URI=your-exact-registered-redirect-uri
SIMKL_CLIENT_ID=your-public-client-id
SIMKL_REDIRECT_URI=http://127.0.0.1:47623/oauth/simkl
SIMKL_AUTH_VERSION=2
```

Configure either provider or both. Leave unused client IDs blank. Restart Cinema after changing the file. An optional `NUVIO_TRACKING_CONFIG` environment variable can select a different absolute configuration path.

Only public app settings belong here. Never put passwords, client secrets, access tokens, or refresh tokens in this file or send them in chat. Keep Cinema's actual account/session storage private.

## 3. Authorize your account manually

Select your Cinema profile, open Settings → Services → Tracking and choose Connect for the configured provider. Trakt displays a device code and verification website. Simkl opens its own authorization page and returns to the local callback. Complete sign-in and approval yourself in the browser, then return to Cinema. Keep Cinema running during the flow.

Check that the provider shows your account, then confirm watch history/library sync with a title you recognize. Each Cinema profile has separate tracking credentials. A successful build or a configured client ID does not prove that account linking succeeded.

If Simkl cannot receive the callback, check that port 47623 is free and the registered redirect matches exactly. Cancel and reconnect if authorization expires. Do not disable firewall/security protections. For revoked or expired credentials, reconnect. Disconnect removes Cinema's local credentials; remove the application's authorization on the provider website too if you want to revoke server-side access.

## What was verified in this release

Local callback routing, PKCE/state parsing and the app's automated tests can be checked without registrations. Real authorization, refresh, scrobbling and account data sync still need your registered applications and manual account approval. No live Trakt/Simkl connection is claimed by this release.

