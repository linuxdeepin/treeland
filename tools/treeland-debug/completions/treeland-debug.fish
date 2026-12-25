# SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
# SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#
# Fish completion for treeland-debug. Installed as
# $DATADIR/fish/vendor_completions.d/treeland-debug.fish.
#
# The word lists mirror debugCommandNames()/fixedArgumentCandidates() in
# tools/treeland-debug/debughelpers.cpp; testCompletionScriptsMatchCommandTable()
# compares them and fails when one side was changed without the other. The `log`
# category list is not spelled out here: it is read from
# treeland-debug-categories.txt next to this file, the same list the REPL embeds.

# The fixed words that may follow the words already typed, one rule per line as
# `<path>|<words>`. The path starts at the command verb; `*` stands for exactly
# one free-form argument and a trailing `**` for any number of them. Mirrors
# fixedArgumentCandidates() in debughelpers.cpp.
set -g _treeland_debug_fixed_table '
event|motion button scroll key
event button|left right middle
event button *|press release click
event key *|press release tap
screenshot|output window
screenshot output **|--compose --layer
damage|highlight tracking record stop
damage highlight|on off color outline-color fade
damage tracking|on off
debug|on off status
log|reset show
listen|--port --host
login *|--password-stdin
'

complete -c treeland-debug -n '__fish_use_subcommand' -a tree -d 'Print the complete window tree'
complete -c treeland-debug -n '__fish_use_subcommand' -a cursor -d 'Print the cursor position'
complete -c treeland-debug -n '__fish_use_subcommand' -a windows -d 'List all toplevel windows'
complete -c treeland-debug -n '__fish_use_subcommand' -a window -d 'Print one window in detail'
complete -c treeland-debug -n '__fish_use_subcommand' -a clients -d 'List connected clients'
complete -c treeland-debug -n '__fish_use_subcommand' -a idle -d 'Print the idle state'
complete -c treeland-debug -n '__fish_use_subcommand' -a shortcuts -d 'List registered shortcuts'
complete -c treeland-debug -n '__fish_use_subcommand' -a log -d 'Show or set the compositor logging rules'
complete -c treeland-debug -n '__fish_use_subcommand' -a scene -d 'Dump the QtQuick scene tree'
complete -c treeland-debug -n '__fish_use_subcommand' -a activate -d 'Activate a window'
complete -c treeland-debug -n '__fish_use_subcommand' -a close -d 'Close a window'
complete -c treeland-debug -n '__fish_use_subcommand' -a minimize -d 'Minimize a window'
complete -c treeland-debug -n '__fish_use_subcommand' -a maximize -d 'Maximize a window'
complete -c treeland-debug -n '__fish_use_subcommand' -a fullscreen -d 'Toggle fullscreen on a window'
complete -c treeland-debug -n '__fish_use_subcommand' -a move -d 'Move a window'
complete -c treeland-debug -n '__fish_use_subcommand' -a resize -d 'Resize a window'
complete -c treeland-debug -n '__fish_use_subcommand' -a workspace -d 'Move a window to a workspace'
complete -c treeland-debug -n '__fish_use_subcommand' -a move-cursor -d 'Move the cursor'
complete -c treeland-debug -n '__fish_use_subcommand' -a event -d 'Inject an input event'
complete -c treeland-debug -n '__fish_use_subcommand' -a screenshot -d 'Capture an output or a window'
complete -c treeland-debug -n '__fish_use_subcommand' -a damage -d 'Control the damage overlay and frame recording'
complete -c treeland-debug -n '__fish_use_subcommand' -a buffernodes -d 'Dump the backdrop blitter texture cache'
complete -c treeland-debug -n '__fish_use_subcommand' -a top -d 'Live window table'
complete -c treeland-debug -n '__fish_use_subcommand' -a events -d 'Live input event stream'
complete -c treeland-debug -n '__fish_use_subcommand' -a watch -d 'Watch one window'
complete -c treeland-debug -n '__fish_use_subcommand' -a login -d 'Submit credentials to DDM from stdin'
complete -c treeland-debug -n '__fish_use_subcommand' -a unlock -d 'Clear Treeland lock state without authentication'
complete -c treeland-debug -n '__fish_use_subcommand' -a no-auth -d 'Open the debug socket to every user for 30 minutes'
complete -c treeland-debug -n '__fish_use_subcommand' -a listen -d 'Expose the CLI over HTTP and WebSocket'
complete -c treeland-debug -n '__fish_use_subcommand' -a debug -d 'Read or write the remoteDebug switch'
complete -c treeland-debug -n '__fish_use_subcommand' -a help -d 'Show the command reference'
complete -c treeland-debug -n '__fish_use_subcommand' -a shell -d 'Start the interactive REPL'

# The fixed words of a path, resolved from the table above at completion time.
# `log` and `listen` keep their own lines below for categories, single rules,
# levels and options; the helper leaves those two to them.
complete -c treeland-debug -a '(__treeland_debug_fixed_args)'
# `log` takes reset, a category or the start of a single rule, and after a
# category a level. `-f` keeps fish from offering the files of the current
# directory on top of those words. reset stays on offer past the first argument
# too (the other three implementations drop it there): the condition has to stay a
# plain `__fish_seen_subcommand_from` for testCompletionScriptsMatchCommandTable()
# to read the words back, and a wrong word is rejected by command parsing anyway.
complete -c treeland-debug -f -n '__fish_seen_subcommand_from log' -a 'reset show'
complete -c treeland-debug -f -n '__fish_seen_subcommand_from log' -a '(__treeland_debug_log_show_categories)'
complete -c treeland-debug -f -n '__fish_seen_subcommand_from log' -a '(__treeland_debug_log_categories)'
complete -c treeland-debug -f -n '__fish_seen_subcommand_from log' -a '(__treeland_debug_log_rule_candidates)'
complete -c treeland-debug -f -n '__fish_seen_subcommand_from log' -a '(__treeland_debug_log_levels)'
complete -c treeland-debug -n '__fish_seen_subcommand_from listen' -l port -r -d 'Port to bind'
complete -c treeland-debug -n '__fish_seen_subcommand_from listen' -l host -r -d 'Address to bind'

# The category list sits next to this file, so it survives installation and a
# build-tree copy without a path lookup; fish expands -a lazily, but the path
# itself is resolved once, here.
set -g __treeland_debug_categories_file (dirname (status -f))/treeland-debug-categories.txt

# The compositor logging categories, offered as `log`'s first argument only: a
# category already on the line means the next word is its level.
function __treeland_debug_log_categories
    test (count (commandline -opc)) -eq 2; or return
    test -r $__treeland_debug_categories_file; or return
    grep -v '^#' $__treeland_debug_categories_file
end

# Categories offered as `log show <category>` — the third word on the line
# must be `show`, so the category list is offered only there, not at the
# `log <category> <level>` position.
function __treeland_debug_log_show_categories
    set -l words (commandline -opc)
    test (count $words) -eq 3; or return
    test "$words[2]" = log; or return
    test "$words[3]" = show; or return
    test -r $__treeland_debug_categories_file; or return
    grep -v '^#' $__treeland_debug_categories_file
end

# A single rule such as `log treeland.input.debug=true` is one word, so its type
# and value are completed inside the word being typed; (commandline -ct) is what
# has been typed of it so far. Same rule as logRuleCandidates() in debughelpers.cpp.
function __treeland_debug_log_rule_candidates
    test (count (commandline -opc)) -eq 2; or return
    set -l cur (commandline -ct)
    if string match -q '*=*' -- $cur
        set -l head (string replace -r '=[^=]*$' '=' -- $cur)
        set -l value (string replace -r '^.*=' '' -- $cur)
        for v in true false
            string match -q -- "$value*" $v; and echo $head$v
        end
        return
    end
    string match -q '*.*' -- $cur; or return
    set -l stem (string replace -r '\.[^.]*$' '' -- $cur)
    set -l segment (string replace -r '^.*\.' '' -- $cur)
    for t in debug info warning critical
        string match -q -- "$segment*" $t; or continue
        echo $stem.$t=true
        echo $stem.$t=false
    end
end

# The level names `log <category> <level>` accepts (warn is warning), offered
# once a category is on the line - but not after reset, which restores the startup
# rules instead.
function __treeland_debug_log_levels
    set -l words (commandline -opc)
    test (count $words) -eq 3; or return
    switch $words[3]
        case reset show
            return
    end
    echo error warning warn info debug
end

# Prints the fixed words that may follow the given typed words (the command verb
# first, then every complete argument), or nothing when the next word is
# free-form. Mirrors fixedArgumentCandidates() in debughelpers.cpp.
function __treeland_debug_fixed_args
    set -l typed (commandline -opc)
    if test (count $typed) -ge 1
        set -e typed[1]
    end
    if test (count $typed) -ge 1; and contains -- $typed[1] log listen
        return
    end
    for line in (string split \n -- $_treeland_debug_fixed_table)
        set -l parts (string split -m 1 '|' -- $line)
        test (count $parts) -eq 2; or continue
        set -l rule (string split ' ' -- $parts[1])
        set -l candidates $parts[2]
        set -l count (count $rule)
        set -l tail 0
        if test $count -gt 0; and test "$rule[$count]" = '**'
            set tail 1
            set count (math $count - 1)
        end
        if test $tail -eq 0; and test (count $typed) -ne $count
            continue
        end
        if test (count $typed) -lt $count
            continue
        end
        set -l match 1
        for i in (seq $count)
            set -l part $rule[$i]
            if test "$part" = '*'; or test "$part" = "$typed[$i]"
                continue
            end
            set match 0
            break
        end
        if test $match -eq 1
            string split ' ' -- $candidates
            return
        end
    end
end
