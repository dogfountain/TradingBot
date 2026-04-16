# Append or merge into ~/.zshrc , Terminal.app "Neon Purple" profile + zsh completion.
# Translucency/blur/neon base colors live in the Terminal profile (plist); .zshrc installs
# the profile and configures tab completion. Requires profile "Clear Dark" as template.

export PATH=$PATH:~/Documents/Documents\ -\ M4\ Pro/payara6/glassfish/bin
export JAVA_HOME=/Library/Java/JavaVirtualMachines/jdk-17.0.1.jdk/Contents/Home
export PATH=$JAVA_HOME/bin:$PATH
export PAYARA_HOME=/Applications/Payara
export PATH=$PAYARA_HOME/bin:$PATH
export PATH="$HOME/.local/bin:$PATH"

ZSH_NEON_TERM_STATE="${XDG_STATE_HOME:-$HOME/.local/state}"
mkdir -p "$ZSH_NEON_TERM_STATE"
_NEON_MARK="$ZSH_NEON_TERM_STATE/terminal_neon_purple.done"

if [[ "$TERM_PROGRAM" == "Apple_Terminal" ]]; then
  _neon_py() {
    python3 <<'PY'
import sys, copy, plistlib
from pathlib import Path
profile, base = "Neon Purple", "Clear Dark"
path = Path.home() / "Library/Preferences/com.apple.Terminal.plist"
if not path.is_file():
    sys.exit(0)
with path.open("rb") as f:
    pl = plistlib.load(f)
ws = pl.get("Window Settings", {})
if base not in ws:
    sys.exit(0)
created = profile not in ws
if created or len(ws.get(profile, {})) < 8:
    ws[profile] = copy.deepcopy(ws[base])
    ws[profile]["name"] = profile
    ws[profile]["BackgroundBlur"] = 0.68
    ws[profile]["BackgroundBlurInactive"] = 0.0
    ws[profile]["BackgroundSettingsForInactiveWindows"] = True
    pl["Window Settings"] = ws
    with path.open("wb") as f:
        plistlib.dump(pl, f)
    print("CREATED" if created else "UPDATED")
PY
  }

  _neon_apply_colors() {
    osascript <<'APPLESCRIPT' >/dev/null 2>&1
tell application "Terminal"
	if not (exists settings set "Neon Purple") then return
	tell settings set "Neon Purple"
		set background color to {6682, 2570, 12000}
		set normal text color to {56000, 42000, 62000}
		set bold text color to {65000, 12000, 65535}
		set cursor color to {12000, 65535, 52000}
	end tell
end tell
APPLESCRIPT
  }

  if [[ ! -f "$_NEON_MARK" ]]; then
    _out="$(_neon_py)"
    if [[ "$_out" == CREATED ]]; then
      defaults write com.apple.Terminal "Default Window Settings" -string "Neon Purple"
      defaults write com.apple.Terminal "Startup Window Settings" -string "Neon Purple"
    fi
    if _neon_apply_colors; then
      touch "$_NEON_MARK"
    else
      echo '[zsh] Neon Purple profile added. Quit Terminal (Cmd+Q), reopen — theme finishes on next shell.' >&2
    fi
  fi
  unset -f _neon_py _neon_apply_colors
fi
unset _NEON_MARK ZSH_NEON_TERM_STATE

autoload -Uz compinit
compinit -C -d "${XDG_CACHE_HOME:-$HOME/.cache}/zsh/.zcompdump-$ZSH_VERSION"

zstyle ':completion:*' menu select=2
zstyle ':completion:*' matcher-list 'm:{a-zA-Z}={A-Za-z}' 'r:|[._-]=* r:|=*' 'l:|=* r:|=*'
zstyle ':completion:*' list-prompt '%SAt %p: TAB for more, or type to narrow%s'
zstyle ':completion:*' select-prompt '%SScrolling: %p%s'

export LS_COLORS='di=1;35:ln=1;95:so=35:pi=35:ex=1;92:bd=35:cd=35:su=1;35:sg=1;35:tw=1;35:ow=1;35:*.zip=1;95:*.tar=1;95:*.gz=1;95'
zstyle ':completion:*' list-colors ${(s.:.)LS_COLORS}
zstyle ':completion:*:*:*:*:descriptions' format '%F{135}-- %d --%f'
zstyle ':completion:*:*:*:*:corrections' format '%F{177}!- %d (errors: %e) -!%f'
zstyle ':completion:*:messages' format '%F{177} %d %f'
zstyle ':completion:*:warnings' format '%F{177} no match for: %d%f'

unsetopt LIST_BEEP
