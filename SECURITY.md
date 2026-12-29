# Security

Report security problems privately with [**Report a vulnerability**](https://github.com/lampsonlnguyen/q2-utilities/security/advisories/new) on this repository's Security tab, not in a public issue or pull request. If the button is not there, open an issue that only asks for a private way to reach the maintainer, without saying what you found.

Useful to know: the version of Utilities, of Q2 Pod and of the firmware, what you did, and what somebody else could do with it. Leave out real credentials, tokens and calendar entries.

Only the latest release gets fixes. If you run a [calendar helper](docs/google-calendar.md), update it with each release: the player cannot do that for you.

## What counts

- **The app on the Q2:** anything that an answer from the internet, a song file or a file on the card can make it do, other than show wrong data. Q2 Pod starts it as an ordinary user, not as root.
- **The calendar helper:** anything that lets somebody else read a calendar, a token or the client secret, or connect their Q2 to another person's calendar.
- **Releases:** anything that puts a ZIP on the release page which this repository's workflow did not build and test.

## What is known

- The to-do list, the saved cities and the copy of the calendar are plain files on the card. Whoever has the card, and every other app on the Q2, can read them. Disconnect deletes the copy of the calendar.
- Weather asks its services over HTTPS, but they see the Q2's internet address and the places it asks about.
- The helper is trusted by whoever connects to it: it can read the calendars of its users. Use your own, or one of somebody you trust.
