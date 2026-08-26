#!/bin/sh
set -eu

materialize()
{
    path=$1
    target=$2

    if [ -L "$path" ]; then
        [ "$(readlink "$path")" = "$target" ]
        return
    fi
    [ -f "$path" ]
    [ "$(cat "$path")" = "$target" ]
    rm "$path"
    ln -s "$target" "$path"
}

materialize deps/picotls/deps/picotest ../../../deps/picotest
materialize deps/quicly/deps/klib ../../../deps/klib
materialize deps/quicly/deps/picotest ../../../deps/picotest
materialize deps/quicly/deps/picotls ../../../deps/picotls
materialize deps/yoml/deps/picotest ../../../deps/picotest
