# Google Calendar integration

Google limited-input OAuth does not support Calendar scopes. Use a browser-based OAuth web application with HTTPS redirect, state validation and PKCE. The helper must keep its client secret and Google refresh tokens server-side; never commit credentials. Pair Q2 using a short-lived one-time code with rate limiting and a high-entropy device credential. Require explicit consent and allow revocation. Request calendar.events.readonly only. The Q2 uses verified HTTPS to retrieve bounded event snapshots, never Google passwords. Cache snapshots atomically on SD; clear on disconnect. Use UTC timestamps for timed events and preserve date-only all-day events. Handle pagination, recurring instances, cancellation, expired credentials and offline failures. Keep network work outside the UI thread. Initial implementation is read-only. Google Cloud OAuth client and deployed HTTPS helper are prerequisites for production login.

### When sync asks you to connect again

If the helper rejects an expired or revoked refresh grant, the Q2 shows **Not Connected**. The saved pairing stays on the player until you choose **Disconnect**. With the helper online, disconnect first and then choose **Connect Google Calendar** to authorize again. If disconnect fails, retry it before reconnecting. For a temporary sync error, try **Sync Now** again without disconnecting.

References: https://developers.google.com/identity/protocols/oauth2/web-server and https://developers.google.com/identity/protocols/oauth2/limited-input-device

Scope: one Google account, primary calendar only. No calendar list or account switching UI.
