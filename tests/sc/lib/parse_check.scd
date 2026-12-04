// Used by ../parse.sh: compiles each file named on the command line, boots no
// server, and exits 0 if every file compiles, 1 if any does not. A file with a
// `// ==== dev ====` line (a synth body) is checked up to that line.
(
var failed = 0;
thisProcess.argv.do { |path|
    var text, cut, note, ok;
    text = File.readAllString(path);
    cut = text.find("// ==== dev ====");
    note = "";
    if (cut.notNil) {
        text = text.copyRange(0, cut - 1);
        note = "  (up to its dev marker)";
    };
    ("---- " ++ path).postln;
    ok = text.compile.notNil;
    if (ok.not) { failed = failed + 1 };
    ((if (ok) { "OK        " } { "REJECTED  " }) ++ path ++ note).postln;
};
("---- " ++ failed ++ " of " ++ thisProcess.argv.size ++ " rejected").postln;
if (failed == 0) { 0.exit } { 1.exit };
)
