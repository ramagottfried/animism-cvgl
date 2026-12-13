# lua-lib/cues

Cues any project can use, such as a speaker test or a camera check. They are ordinary cues
(`init` / `update` / `close`). A project's `set-cue-order` can list one like any other cue;
unlisted, it has cue number 0.

Go to one by name: `c <name>` in `lua_cli`, `/cue "<name>"` over OSC, or `"default_cue": "<name>"`
in the config's `lua` block. A name is looked for in the project's cue folder first, then here, so
a project's own file of the same name wins. `dev/foo` and `dev.foo` both name `dev/foo.lua`.

Cues placed here appear in the "Cue" menu in `lua_core`'s inspector (choose one to enter it) and in
the console's `l`, by canonical name (`dev/foo.lua` is `dev.foo`).

Saving a file here reloads the current cue, as a save in the project does.
