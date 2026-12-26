# Google Calendar integration

Google limited-input OAuth does not support Calendar scopes. Use a browser-based OAuth web application with HTTPS redirect, state validation and PKCE. The helper must keep its client secret and Google refresh tokens server-side; never commit credentials. Pair Q2 using a short-lived one-time code with rate limiting and a high-entropy device credential. Require explicit consent and allow revocation. Request calendar.events.readonly only. The Q2 uses verified HTTPS to retrieve bounded event snapshots, never Google passwords. Cache snapshots atomically on SD; clear on disconnect. Keep timed events in the calendar's own time zone, as Google returns them, and preserve date-only all-day events. Handle pagination, recurring instances, cancellation, expired credentials and offline failures. Keep network work outside the UI thread. Initial implementation is read-only. Google Cloud OAuth client and deployed HTTPS helper are prerequisites for production login.

### When sync asks you to connect again

If the helper rejects an expired or revoked refresh grant, the Q2 shows **Not Connected**. With the helper online, choose **Connect Google Calendar** to authorize again: it removes the old pairing first. If it shows **Unavailable**, try it again. For a temporary sync error, try **Sync Now** again.

The same happens if the token in the helper's database is damaged. Nobody can read such a token, so the helper cannot have Google revoke it: remove the app's access in your Google Account before you connect again.

References: https://developers.google.com/identity/protocols/oauth2/web-server and https://developers.google.com/identity/protocols/oauth2/limited-input-device

## Running the helper

In Google Cloud, in one project:

- Enable the Google Calendar API. Without it, a Q2 connects but never syncs.
- Create an OAuth client of the type "Web application". Its authorized redirect URI is the helper's address with `/callback` at the end, such as `https://calendar.example.org/callback`.
- While the publishing status is "Testing", only the test users listed there can sign in, and [Google ends each connection after seven days](https://support.google.com/cloud/answer/15549945).

On the server, the helper needs Python 3.10 or newer (on Debian and Ubuntu also the package `python3-venv`) and these environment variables:

| Variable | Value |
| --- | --- |
| `PUBLIC_BASE_URL` | The helper's address on the internet, such as `https://calendar.example.org`. |
| `GOOGLE_CLIENT_ID`, `GOOGLE_CLIENT_SECRET` | From the OAuth client. |
| `CALENDAR_DB` | The file with the connected Q2s, somewhere it survives an update. If this is not set: `calendar-sessions.sqlite3` in the folder the helper is started from. |

For example, with gunicorn behind an HTTPS proxy on the same computer:

```sh
cd tools/calendar_helper
python3 -m venv venv
venv/bin/pip install -r requirements.txt gunicorn
venv/bin/gunicorn --workers 1 --threads 8 --bind 127.0.0.1:5000 app:app
```

The proxy has to pass on the whole address with its query string, the cookies in both directions, and the `Authorization` header. Without the cookies nobody can finish a sign-in.

**Run one process, and one copy of the helper.** It keeps the sign-ins that are under way in memory, and a second process does not know them. With more than one, a Q2 that has just shown its link can go back to **Not Connected**, the link can fail, and **Disconnect** during a sign-in can leave the helper with a Google token that is still valid. Use more threads instead.

Restarting the helper ends the sign-ins under way. Connected Q2s stay connected.

To update the helper, replace `app.py` and `requirements.txt` with the new ones, run the `pip` line above again with `--upgrade --upgrade-strategy eager` after `install`, and restart gunicorn. Without the second option, the packages that Flask and Requests need stay as old as they are. Keep the database: without it every Q2 has to connect again. The Q2s need no update for this.

## The helper's address on the Q2

Put the address in a file named `calendar-server.txt` in the app's folder on the card. That is `.q2/apps/utilities/` or `.utilities/`, whichever has `q2-utilities` in it. The file has one line:

```text
https://calendar.example.org
```

It has to begin with `https://` in small letters, with no space before it. Save it as plain text in UTF-8, not UTF-16. Calendar reads it each time it is opened. If the file is missing or the address is wrong, **Connect Google Calendar** shows no link. It says **Unavailable**, and with a wrong address **Not Connected** again a few seconds later.

**Before you change the address to another helper, choose Disconnect and wait until it says Not Connected.** The Q2 does not note which helper its credential is from. As soon as Calendar is opened, the Q2 sends the credential to the address in the file. **Connect** or **Disconnect** then deletes it from the Q2, and the first helper is left with a Google token that is still valid.

- If it says **Unavailable** because the old helper no longer runs, change the address all the same, and remove the app's access in your Google Account.
- If you have changed the address already, put the old one back and choose **Disconnect**.
- If you have used **Connect** or **Disconnect** with the new address, that no longer helps: remove the app's access in your Google Account.
- If it is the same helper with the same database, and only its address is new, there is nothing to do.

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
map $binary_remote_addr $q2_caller {
    # IPv6: the first half of the address. One caller has all the addresses that share it.
    "~(?s)^(?!\x00{8})(?<q2_network>.{8}).{8}$" $q2_network;
    default $binary_remote_addr;
}
limit_req_zone $q2_caller zone=q2_pair:1m rate=6r/m;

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
