#pragma once
#include <QString>

namespace serialctl::qt::sftpShell {

// These bytes go through an interactive line editor. Never pass control keys
// from server-provided filenames, even inside a quoted shell argument.
inline QByteArray enter(QString directory, const QString& name) {
    if (!directory.startsWith('/') || name.isEmpty() || name.contains('/') ||
        name == "." || name == "..") return {};
    if (!directory.endsWith('/')) directory += '/';
    directory += name;
    for (const auto c : directory)
        if (c.category() == QChar::Other_Control || c == QChar::LineSeparator ||
            c == QChar::ParagraphSeparator) return {};
    directory.replace("'", "'\\''");
    return "cd -- '" + directory.toUtf8() + "'\r";
}

// OSC 7 is consumed by TerminalModel on the same interactive SSH channel.
// Keep the one-shot query independent of the user's prompt configuration.
inline QByteArray query(bool install) {
    const QByteArray report = R"sh(printf '\033]7;file://localhost%s\007' "$(pwd -P | sed 's/%/%25/g')")sh";
    if (!install) return report + '\r';
    return "__serialctl_cwd() { " + report + "; }; "
        R"sh(if [ -n "$BASH_VERSION" ]; then case "$(declare -p PROMPT_COMMAND 2>/dev/null)" in )sh"
        R"sh('declare -a '*) [[ " ${PROMPT_COMMAND[*]} " == *' __serialctl_cwd '* ]] || PROMPT_COMMAND+=(__serialctl_cwd);; )sh"
        R"sh(*) case ";${PROMPT_COMMAND-};" in *';__serialctl_cwd;'*) ;; *'; __serialctl_cwd;'*) ;; *) case "${PROMPT_COMMAND-}" in )sh"
        R"sh(''|*';') PROMPT_COMMAND="${PROMPT_COMMAND-}__serialctl_cwd";; *) PROMPT_COMMAND="$PROMPT_COMMAND;__serialctl_cwd";; esac;; esac;; esac; )sh"
        R"sh(elif [ -n "$ZSH_VERSION" ]; then (( ${precmd_functions[(Ie)__serialctl_cwd]} )) || precmd_functions+=(__serialctl_cwd); )sh"
        R"sh(else printf 'Shell unsupported: use manual path\n'; fi; __serialctl_cwd)sh" "\r";
}
}
