# Mucke, Baby! command line

Start the desktop app (version 1.10.20 or later) in your user session. On Linux, run `mucke-baby` from your
PATH. On macOS, use the `mucke-baby` executable inside the app bundle, for
example `/Applications/Mucke, Baby!.app/Contents/MacOS/mucke-baby`. The same
path relative to the bundle works with a local build.

```sh
mucke-baby find --name 'Jazz'
mucke-baby find --group 'Late Night'
mucke-baby play 10000000-0000-4000-8000-000000000001
mucke-baby current-title
```

Each command returns one UTF-8 JSON object on standard output on success.

| Command | Result |
| --- | --- |
| `find --name QUERY` | `{"stations":[{"id":"…","name":"Jazz Radio","enabled":true,"groups":["Late Night"]}]}` |
| `find --group QUERY` | The same fields for stations in matching saved groups. A station appears once even if multiple groups match. |
| `play STATION_ID` | `{"station_id":"…"}` when the app accepts the playback request. Stream connection and buffering happen asynchronously. |
| `current-title` | `{"title":"Artist - Song"}` for the title at the current listening position, or `{"title":null}` if unavailable. |

Search uses a case-insensitive substring of the saved name or group name. The
results include disabled stations, preserve library order and list all group
memberships. An empty result is `{"stations":[]}`. Each `id` is the saved
station's UUID, so scripts can use it even if the station is renamed. `play`
accepts UUIDs in either case. Only enabled saved stations with valid HTTP(S)
addresses can be played. A request to play the same active station with the same
address leaves playback in place. Starting or switching stations through the CLI
requires recording to be off in the app.

The CLI controls the running desktop app without bringing its window forward.
Search and title queries read the app's in-memory state. On Linux the CLI finds
the instance in the current `XDG_DATA_HOME` and uses the same default data path
as the app. A local test can set a separate `XDG_DATA_HOME` for both processes.

Exit status is `0` for success, `2` for invalid arguments and `1` for an app or
control error. Errors are written as `{"error":"CODE"}` to standard error. Start
the app before retrying `app_unavailable`. `control_unavailable` means that no
valid response arrived in time. After a `play` timeout you can check the current
title or retry the same ID. A `station_unavailable` or `unsafe_station`
error means the requested station is disabled, missing, or has an invalid
address. `recording_enabled` asks you to turn off recording before starting or
switching stations. For `result_too_large`, narrow the search term.
