# Google Calendar integration

Google limited-input OAuth does not support Calendar scopes. Use a browser-based OAuth web application with HTTPS redirect, state validation and PKCE. The helper must keep its client secret and Google refresh tokens server-side; never commit credentials. Pair Q2 using a short-lived one-time code with rate limiting and a high-entropy device credential. Require explicit consent and allow revocation. Request calendar.events.readonly only. The Q2 uses verified HTTPS to retrieve bounded event snapshots, never Google passwords. Cache snapshots atomically on SD; clear on disconnect. Use UTC timestamps for timed events and preserve date-only all-day events. Handle pagination, recurring instances, cancellation, expired credentials and offline failures. Keep network work outside the UI thread. Initial implementation is read-only. Google Cloud OAuth client and deployed HTTPS helper are prerequisites for production login.

References: https://developers.google.com/identity/protocols/oauth2/web-server and https://developers.google.com/identity/protocols/oauth2/limited-input-device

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
