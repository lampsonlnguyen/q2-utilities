# Google Calendar integration

Google limited-input OAuth does not support Calendar scopes. Use a browser-based OAuth web application with HTTPS redirect, state validation and PKCE. The helper must keep its client secret and Google refresh tokens server-side; never commit credentials. Pair Q2 using a short-lived one-time code with rate limiting and a high-entropy device credential. Require explicit consent and allow revocation. Request calendar.events.readonly only. The Q2 uses verified HTTPS to retrieve bounded event snapshots, never Google passwords. Cache snapshots atomically on SD; clear on disconnect. Use UTC timestamps for timed events and preserve date-only all-day events. Handle pagination, recurring instances, cancellation, expired credentials and offline failures. Keep network work outside the UI thread. Initial implementation is read-only. Google Cloud OAuth client and deployed HTTPS helper are prerequisites for production login.

### When sync asks you to connect again

If the helper rejects an expired or revoked refresh grant, the Q2 shows **Not Connected**. With the helper online, choose **Connect Google Calendar** to authorize again: it removes the old pairing first. If it shows **Unavailable**, try it again. For a temporary sync error, try **Sync Now** again.

References: https://developers.google.com/identity/protocols/oauth2/web-server and https://developers.google.com/identity/protocols/oauth2/limited-input-device

## The helper's certificate

The Q2 checks the helper's certificate against the firmware's own list, `/etc/scrobble-ca.pem`, which is short: Let's Encrypt (ISRG Root X1 and X2), Google Trust Services (GTS Root R1, R3 and R4), Sectigo (USERTrust ECC and Public Server Authentication Root E46) and DigiCert (Global Root G2), as of December 2026. With a certificate from anyone else, or one you signed yourself, the Q2 shows **Unavailable**. Let the HTTPS proxy offer TLS 1.2 or 1.3; older versions are retired.

## Tokens saved before they were encrypted

The helper encrypts the refresh tokens in its database. A token that an older helper saved is encrypted the next time its Q2 syncs, so one of a Q2 that never comes back stays readable. This counts them:

```sh
sqlite3 calendar-sessions.sqlite3 "SELECT count(*) FROM sessions WHERE refresh NOT LIKE 'v1.%'"
```

Once every Q2 still in use has synced, delete the others:

```sh
sqlite3 calendar-sessions.sqlite3 "PRAGMA secure_delete=ON; DELETE FROM sessions WHERE refresh NOT LIKE 'v1.%'"
```

A Q2 deleted this way has to connect again. Google accepts its old token until you remove the app's access in that Google Account.

Backups of the database from that time hold readable tokens too: delete them. If somebody else could have read one, choose **Disconnect** on each Q2, which has Google revoke its token, and connect again.

## Rate limit

`/pair` and `/pair-native` answer anyone, and behind the HTTPS proxy every caller has the proxy's address, so the helper cannot tell them apart. Limit them for each address in the proxy. For nginx, next to the helper's own `location`:

```nginx
# in the http block
limit_req_zone $binary_remote_addr zone=q2_pair:1m rate=6r/m;

# in the server block
location ~ ^/pair(-native)?$ {
    limit_req zone=q2_pair burst=5 nodelay;
    limit_req_status 429;
    proxy_pass http://127.0.0.1:5000;
}
```

Use the helper's real address in `proxy_pass`. Pairing a Q2 takes one request.

Scope: one Google account, primary calendar only. No calendar list or account switching UI.

## If pairing ends while Google is responding

If you disconnect or pairing expires while the helper is waiting for Google, the Q2 stays disconnected. The helper asks Google to revoke the late refresh token, or the access token if that is all Google returned. [Google's revocation rules](https://developers.google.com/identity/protocols/oauth2/web-server#tokenrevoke) cover the account's grant across the project, so other clients using the same account and Google Cloud project may also need to reconnect.

If the browser says revocation could not be confirmed, remove the app's access in your Google Account before starting a new pairing. The helper makes one revocation request and does not store a late token for a later retry.
