# HiveMind portraits

These 240 × 240 SVGs are the source artwork for the desktop, web and Android
clients. Each portrait uses a transparent surround, a hexagonal badge and
a head-and-shoulders pose designed to read at 32 px. The human portrait,
`user.svg`, is the default for the desktop user and the final image fallback.

## Agent portraits

| Group | Avatar IDs |
|---|---|
| Bees | `queen-bee`, `worker-bee`, `drone-bee`, `honey-bee`, `bumblebee` |
| Wings | `ladybug`, `butterfly`, `blue-butterfly`, `dragonfly`, `firefly` |
| Garden | `caterpillar`, `snail`, `ant`, `beetle`, `spider` |
| Other portraits | `moth`, `grasshopper`, `worm`, `mantis`, `cricket` |

Keep these IDs and their order stable. Saved selections use the ID and
automatic selection hashes the agent name into this list. Desktop chat and
voice share `hv::avatarNames()` in [Avatars.cpp](../../voice/src/Avatars.cpp).
Picker labels expand the ID into a name such as **Queen Bee**.

## Updating artwork

Edit the SVGs here. Keep paths self-contained and use no external fonts or
linked images. Run from the repository root with librsvg installed.

```sh
for f in hive-client/data/avatars/*.svg; do
    id=$(basename "$f" .svg)
    if [ "$id" != user ]; then cp "$f" "web/dist/avatars/$id.svg"; fi
    rsvg-convert -w 192 -h 192 -o "hive-android/app/src/main/assets/avatars/$id.png" "$f"
done
```

Bump the asset query in `web/dist/js/avatars.js` and the script query in
`web/dist/index.html`. Rebuild the desktop and Android clients to refresh
their embedded resources. Check the small picker tiles and the chat portraits.
