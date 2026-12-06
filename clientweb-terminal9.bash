# ClientWeb commands for Terminal9 interactive Bash panes.
[[ ${BASH_VERSION-} ]] || return 0

_terminal9_clientweb_default_launcher=
_terminal9_clientweb_source=${BASH_SOURCE[0]}
_terminal9_clientweb_source_dir=${_terminal9_clientweb_source%/*}
[[ $_terminal9_clientweb_source_dir == "$_terminal9_clientweb_source" ]] &&
    _terminal9_clientweb_source_dir=.

for _terminal9_clientweb_candidate in \
    "$_terminal9_clientweb_source_dir/clientweb" \
    "$HOME/CascadeProjects/clientweb terminal9 plugin/clientweb" \
    "$HOME/CascadeProjects/clientweb/clientweb"; do
    if [[ -x $_terminal9_clientweb_candidate ]]; then
        _terminal9_clientweb_default_launcher=$_terminal9_clientweb_candidate
        break
    fi
done
if [[ -z $_terminal9_clientweb_default_launcher ]]; then
    _terminal9_clientweb_default_launcher=$(type -P clientweb 2>/dev/null) || :
fi
unset _terminal9_clientweb_source _terminal9_clientweb_source_dir
unset _terminal9_clientweb_candidate

clientweb() {
    local launcher
    if [[ -n ${CLIENTWEB_LAUNCHER:-} ]]; then
        launcher=$CLIENTWEB_LAUNCHER
    elif [[ -n ${CLIENTWEB_PLUGIN_ROOT:-} ]]; then
        launcher=$CLIENTWEB_PLUGIN_ROOT/clientweb
    else
        launcher=$_terminal9_clientweb_default_launcher
    fi
    if [[ -z $launcher || ! -x $launcher ]]; then
        printf 'ClientWeb: launcher not found; set CLIENTWEB_LAUNCHER or CLIENTWEB_PLUGIN_ROOT.\n' >&2
        return 127
    fi
    "$launcher" "$@"
}

url() {
    if [[ $# -eq 0 ]]; then
        printf 'Usage: url [private] <address or search terms>\n' >&2
        return 2
    fi
    if [[ $1 == private ]]; then
        shift
        if [[ $# -eq 0 ]]; then
            printf 'Usage: url private <address or search terms>\n' >&2
            return 2
        fi
        clientweb --private "$*"
    else
        clientweb "$*"
    fi
}
