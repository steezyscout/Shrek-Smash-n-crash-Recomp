"""The PC port's own menu screens, added to the game's front end (common/levels/structure/structure.ent) by the pack
builder (tools/packbuild.py), which always runs while the mods folder is on.

- OPTIONS gets a "Video" entry under "Sound": VIDEO OPTIONS, one row per setting ("<setting>: <value>"; left /
  right change the value, A: next, going round).
- CONTROLLER OPTIONS becomes CONTROLS: Vibration, then "Keyboard" and "Controller" (each opens a remap screen) and
  "Reset to Defaults". Both open one remap screen (the front end does not take two more screens) that has only
  its title: the port draws the remap table over it (port/runtime/ui.c).

The text and the values are the port's (port/runtime/settings.c, input.c): the rows use text ids of PSP-only
screens and messages (network play, Memory Stick), which the GameCube version never shows; the runtime supplies
their text (hook 0x801686A8) and reacts to the rows' LeftPressed / RightPressed / Activated outputs (hook
0x8015D4BC). Keep the ids here and in settings.c the same.

  python tools/portui.py <structure.ent in> <out>     (standalone, for tests)
"""
import os
import re
import sys

# text ids (name : what the port shows)
TITLE = 'UI_TTL_MULTIPLAYER_MODE'        # VIDEO OPTIONS
ENTRY = 'UI_MM_HOST_GAME'                # Video
ROWS = [('Refresh', 'UI_MM_JOIN_GAME'),             # Refresh Rate: 60 Hz
        ('Aspect', 'UI_TTL_WAITING_FOR_PLAYERS'),   # Aspect Ratio: 4:3
        ('Resolution', 'UI_WFP_KICK_PLAYER'),       # Resolution: 1x
        ('Filtering', 'UI_WFP_LAUNCH_GAME'),        # Filtering: Off
        ('Fullscreen', 'SAVELOAD_SAVING_PSP'),         # Fullscreen: Off (borderless)
        ('Fps', 'SAVELOAD_AUTOSAVING_PSP'),            # FPS Counter: Off
        ('Ping', 'SAVELOAD_DELETING_PSP'),             # Show Ping: Off
        ('TickRate', 'SAVELOAD_GAME_NOGAMEDATA_PSP')]   # Online Tick Rate: 60/s (the host's: karts' and enemies' updates)
HELP = 'UI_TTL_SEARCHING_FOR_HOSTS'      # the Video rows' help line
# CONTROLS (the vibration screen) and the two remap screens
CTL_ROWS = [('Keyboard', 'SAVELOAD_GAME_NOCARD_DEL_PSP'),          # Remap Controls (its page: Device keyboard / controller)
            ('Reset', 'SAVELOAD_FORMAT_QUERY_PSP')]                 # Reset to Defaults
# ONE remap screen for both (the front end does not load with two more screens - the game stopped at a null call):
# the port fills it for the keyboard or the controller, whichever row opened it
KB_TITLE = 'SAVELOAD_FORMATTING_PSP'                                # KEYBOARD 1/4 / CONTROLLER 1/4
KB_ROWS = [('K%d' % k, n) for k, n in enumerate(['SAVELOAD_DISABLE_AS_QUERY_PSP', 'SAVELOAD_FORMAT_FAILED_PSP',
                                                 'SAVELOAD_FORMAT_SUCCEEDED_PSP', 'SAVELOAD_FORMATFAIL_NOCARD_PSP',
                                                 'SAVELOAD_GAME_NOCARD_PSP'])]
REMAP_HELP = 'SAVELOAD_OVERWRITE_QUERY_PSP'                         # the remap rows' help line
# the remap screen's rows (as Options > Video: lines on one banner): the actions, then Reset to Defaults - text ids
# of PSP-only messages, the same order as port/runtime/settings.c RID
REMAP_ROWS = [('R%d' % k, n) for k, n in enumerate([
    'SAVELOAD_DISABLE_AS_QUERY_PSP', 'SAVELOAD_FORMAT_FAILED_PSP', 'SAVELOAD_FORMAT_SUCCEEDED_PSP',
    'SAVELOAD_FORMATFAIL_NOCARD_PSP', 'SAVELOAD_QUERY_LOAD_PSP', 'GAME_REMOVED_PSP', 'SAVELOAD_SAVEFAIL_NOCARD_PSP',
    'SAVELOAD_DATAEXISTS_PSP', 'SAVELOAD_DATAEXISTS_BACKONLY_PSP', 'NAME_FFA_ARENA_PSP',
    'SAVELOAD_GAME_BOOT_CARDWITHNOROOM_PSP', 'SAVELOAD_LOAD_FAILED_CORRUPT_PSP'])]
REMAP_Y0, REMAP_STEP, REMAP_SCALE = -114.0, 20.0, (9.0, 5.6)        # its rows: 12 of them, closer

# MULTIPLAYER (online play, PC_PORT_PLAN 7.8 / 7.12): the main menu's Multiplayer opens the PSP's network type screen
# (StructureScreen_NetworkedMPType, in the front end but never shown on the GameCube), with the rows Local (the
# game's split screen: what Multiplayer did), Host and Join. ONLINE IS LOBBY FIRST (user, 2026-11-25): Host puts the
# game in its host mode (GameDatabaseAccessor SetMultiPlayer_Server) and starts the game's EntityNetworkServer: its
# InitialisationSuccess opens the PSP's "players joining" screen = the HOST LOBBY (player rows, LAN / Online, Start Game,
# B / Back);
# Start Game -> the game's mode select -> track / cup / arena -> (the PSP started its server here) every player's
# character select (GameDatabaseAccessor Test_NumberOfNetworkedPlayers). Join puts the game in its client mode and
# starts EntityNetworkClient: its InitialisationSuccess opens the PSP's "searching for hosts" screen = JOIN (games
# found, Enter Address, Back); connected (port/runtime/netmgr.c fires the client's ConnectedToServer) -> the PSP's
# client "players joining" screen = the CLIENT LOBBY (player rows, status, Leave); the host at character select ->
# the client's AllClientsConnected -> its character select. The PSP list widgets of those screens are stripped on the
# GameCube (switched off here); the rows are buttons (made from the vibration toggle, as Options > Video) whose text
# the runtime writes (text ids of PSP-only messages; keep them the same in port/runtime/settings.c).
MP_TITLE = 'SAVELOAD_GAME_NOCARD_PSP'                               # MULTIPLAYER
MP_ROWS = [('Local', 'UI_MM_ADHOC_MULTIPLAYER'), ('HostGame', 'UI_MM_NETWORKED_MULTIPLAYER'),
           ('JoinGame', 'SAVELOAD_GAME_CARDWITHROOM_PSP')]
ONLINE_HELP = 'SAVELOAD_LOAD_PSP'                                   # the online screens' status line
ONLINE_SCREENS = [
    # screen, title button, title id, tag, rows (tag, text id), the row with the focus (a screen takes at most 6 rows:
    # a 7th crashed the front end - B / Back leaves the host lobby: its Popped stops the server)
    ('StructureScreen_NetworkedMPServerConnectingClientsOnServer', 'StructureButton2D_NMP_PlayersJoining',
     'NETWORK_HOST_DISCONNECTED', 'OLH',
     [('P1', 'NETWORK_WLAN_OFF'), ('P2', 'NETWORK_CLIENT_DISCONNECTED_IN_SETUP'), ('P3', 'NETWORK_REJECTED'),
      ('P4', 'NETWORK_FULL'), ('Type', 'SAVELOAD_LOAD_FAILED_PSP'), ('Start', 'NETWORK_NICKNAME_HAS_UNKNOWN_CHARS')],
     'Start'),
    ('StructureScreen_NetworkedMPServerConnectingClientsOnClient', 'StructureButton2D_NMP_PlayersJoining1',
     'NETWORK_CLIENT_DISCONNECTED', 'OLC',
     [('P1', 'NETWORK_DISCONNECTED'), ('P2', 'NETWORK_HOST_DISCONNECTED_WAITINGFORPLAYERS'),
      ('P3', 'NETWORK_KICKED_BY_HOST'), ('P4', 'UI_NETWORKMULTIPLAYERQUITQUERY'), ('Status', 'SAVELOAD_GAME_NOCARD2_PSP'),
      ('Leave', 'SAVELOAD_GAME_CARDWITHROOM_DIFFERENTCARD_PSP')], 'Leave'),
    ('StructureScreen_NetworkedMPClientSearchingServers', 'StructureButton2D_NMP_SEARCHINGHOSTS',
     'NETWORK_TIMEOUT', 'OLJ',
     [('G1', 'SAVELOAD_GAME_CARDWITHNOROOM_PSP'), ('G2', 'SAVELOAD_AUTOSAVE_DESCRIPTION1_PSP'),
      ('G3', 'SAVELOAD_RECREATE_QUERY_PSP'), ('G4', 'SAVELOAD_CREATE_SUCCEEDED_PSP'),
      ('Address', 'SAVELOAD_SAVE_SUCCEEDED_PSP'), ('Back', 'SAVELOAD_CREATE_FAILED_PSP')], 'G1'),
]

# the LAN / Online switch's confirm box: message, Yes, No (texts: port/runtime/netmgr.c)
CONFIRM = ('SAVELOAD_LOAD_FAILED_NOCARD_PSP', 'SAVELOAD_SAVE_FAILED_PSP', 'SAVELOAD_CONTINUE_WITHOUT_SAVING_PSP')

E = '|_ENTITIES|'
SCREEN_X = -3200.0


def block(text, name):
    """(start, end) of the entity block named name (the line with the class and name to its closing brace)"""
    m = re.search(r'\n\t\w+ \|_ENTITIES\|%s\r?\n' % re.escape(name), text)
    if not m:
        raise ValueError('structure.ent: no entity %s' % name)
    s = m.start() + 1
    depth, i = 0, text.index('{', s)
    while True:
        c = text[i]
        if c == '{':
            depth += 1
        elif c == '}':
            depth -= 1
            if depth == 0:
                return s, i + 1
        i += 1


def get(text, name):
    s, e = block(text, name)
    return text[s:e]


def rename(blk, old, new):
    return blk.replace(E + old, E + new, 1)


def set_xy(blk, x=None, y=None, z=None):
    """the translation row of the Transform (4th row)"""
    def f(m):
        vx = float(m.group(1)) if x is None else x
        vy = float(m.group(2)) if y is None else y
        vz = m.group(3) if z is None else '%f' % z
        return '\t\t\t%f %f %s %s' % (vx, vy, vz, m.group(4))
    return re.sub(r'\t\t\t(-?[\d.]+) (-?[\d.]+) (-?[\d.]+) (1\.000000)', f, blk, count=1)


def get_y(blk):
    return float(re.search(r'\t\t\t-?[\d.]+ (-?[\d.]+) -?[\d.]+ 1\.000000', blk).group(1))


def set_field(blk, decl, value):
    """set (or add before the closing brace) a field line like 'fp32 m_fGameCubeTranslationY'"""
    line = '\t\t%s = %s' % (decl, value)
    pat = re.compile(r'\t\t%s = [^\r\n]*' % re.escape(decl))
    if pat.search(blk):
        return pat.sub(line.replace('\\', '\\\\'), blk, count=1)
    nl = '\r\n' if '\r\n' in blk else '\n'
    i = blk.rindex(nl, 0, blk.rindex('}')) + len(nl)           # the start of the closing brace's line
    return blk[:i] + line + nl + blk[i:]


def drop_field(blk, decl):
    return re.sub(r'\t\t%s = [^\r\n]*\r?\n' % re.escape(decl), '', blk)


FRAME_KEYS = ('m_uFrameFlip', 'm_uFrameOrientation', 'm_szFrameName', 'm_fOffsetXFrame', 'm_fOffsetYFrame')


def frame_lines(blk):
    return [l for l in blk.splitlines() if any(k in l for k in FRAME_KEYS)]


def with_frames(blk, lines):
    """the button's frame look (flag colours / flips) replaced by lines (from another row: rows alternate)"""
    out = [l for l in blk.splitlines() if not any(k in l for k in FRAME_KEYS)]
    i = max(k for k, l in enumerate(out) if l.strip() == '}')
    nl = '\r\n' if '\r\n' in blk else '\n'
    return nl.join(out[:i] + lines + out[i:])


# OPTIONS > VIDEO as one banner (user 2026-11-26, a mock-up: one horn, one tall flag, the settings as lines of text
# on it - more rows fit): the rows have no flags of their own and smaller text; a button behind them (no events, not
# in the focus chain, an empty text: VIDEO_BG) draws the game's tall flag (its message boxes') and a horn on top.
VIDEO_BG = 'SAVELOAD_CREATING_PSP'                                 # the banner behind the Video rows (no text)
VIDEO_Y0, VIDEO_STEP = -120.0, 26.0                                # the first row, the rows' spacing
VIDEO_BG_TOP, VIDEO_BG_STEP = -128.0, 30.0                         # the banner: its top piece, the pieces' spacing
# (as many pieces as rows; settings.c settings_compact_row lists the rows' text ids for the mouse - keep it in step)
VIDEO_HORN_DY = 0.0                                                # the horn from the top piece
VIDEO_BG_Z, VIDEO_BG_DZ = 7.5, -0.05                               # the pieces' depth (the rows: 7.033)
COMPACT_SCALE = (10.0, 6.5)                                        # a compact row's text (a normal row: 13 x 8)


def set_scale(blk, sx, sy):
    """the Transform's first two rows (the text's width / height scale)"""
    blk = re.sub(r'			-?[\d.]+ 0\.000000 0\.000000 0\.000000', '			%f 0.000000 0.000000 0.000000' % sx, blk, count=1)
    return re.sub(r'			0\.000000 -?[\d.]+ 0\.000000 0\.000000', '			0.000000 %f 0.000000 0.000000' % sy, blk, count=1)


def screen(text, name, tag, title_id, rows, x, y0, step, arrows, help_id, compact=None):
    """a new screen (a copy of SOUND OPTIONS' screen and title) with rows made from the vibration toggle; returns
    (entity blocks, connections, row entity names)"""
    snd = get(text, 'StructureButton2D_OP_Sound')
    look_a, look_b = frame_lines(snd), frame_lines(get(text, 'StructureButton2D_OP_Controls'))
    scr = rename(get(text, 'StructureScreen_SoundOptions'), 'StructureScreen_SoundOptions', name)
    scr = set_xy(scr, x=x)
    title = rename(get(text, 'StructureButton2D_OS_SOUND_OPTIONS'), 'StructureButton2D_OS_SOUND_OPTIONS', 'StructureButton2D_%s_TITLE' % tag)
    title = set_field(set_xy(title, x=x), 'LocalisedText m_nStringValue', '"%s"' % title_id)
    vib = get(text, 'StructureButton2D_OPC_Vibration')
    blocks, names = [scr, title], []
    for k, (rtag, tid) in enumerate(rows):
        n = 'StructureButton2D_%s_%s' % (tag, rtag)
        r = rename(vib, 'StructureButton2D_OPC_Vibration', n)
        r = drop_field(drop_field(r, 'enum m_uVariableType'), 'LocalisedText m_nStringValueOption')
        r = set_field(r, 'LocalisedText m_nStringValue', '"%s"' % tid)
        if arrows:
            r = set_field(r, 'TSEBool m_bShowArrows', '1')
        r = set_field(r, 'LocalisedText m_nStringValueHelp', '"%s"' % help_id)
        if k:
            r = drop_field(r, 'TSEBool m_bSetFocusOnEnable')
        r = set_xy(r, x=x, y=y0 - step * k)
        if compact:                                              # text only (the banner is behind)
            r = with_frames(r, [])
            r = set_scale(r, *(compact[4] if len(compact) > 4 else COMPACT_SCALE))
        else:
            r = with_frames(r, look_a if k % 2 == 0 else look_b)
        blocks.append(r)
        names.append(n)
    if compact:                                                  # the banner: drawn first (behind the rows)
        top, nseg, seg_step, horn_dy = compact[:4]
        flag = [l for l in look_a if not re.search(r'[A-Za-z]2 = ', l)]   # (the row's flags, no horn: frame 2)
        horn = [l for l in look_a if re.search(r'[A-Za-z]2 = ', l)]
        bgs, c0 = [], []
        for k in range(nseg + 1):                                # the flag pieces top down (a lower one covers the
            bn = 'StructureButton2D_%s_BG%d' % (tag, k)          #  zigzag of the one above), then the horn
            bg = rename(vib, 'StructureButton2D_OPC_Vibration', bn)
            bg = drop_field(drop_field(bg, 'enum m_uVariableType'), 'LocalisedText m_nStringValueOption')
            bg = drop_field(drop_field(bg, 'TSEBool m_bSetFocusOnEnable'), 'TSEBool m_bShowArrows')
            bg = set_field(bg, 'LocalisedText m_nStringValue', '"%s"' % VIDEO_BG)
            bg = set_field(bg, 'TSEBool m_bAllowEvents', '0')
            if k < nseg:
                bg = set_xy(bg, x=x, y=top - seg_step * k, z=VIDEO_BG_Z + VIDEO_BG_DZ * k)
                bg = with_frames(bg, flag)
            else:
                bg = set_xy(bg, x=x, y=top + horn_dy)
                bg = with_frames(bg, horn)
            bgs.append(bg)
            c0 += [link(name, S + 'Output_GainedFocus', bn, B + 'Input_ScreenEnable'),
                   link(name, S + 'Output_LostFocus', bn, B + 'Input_ScreenDisable')]
        blocks[2:2] = bgs
    else:
        c0 = []
    c = c0
    for n in ['StructureButton2D_%s_TITLE' % tag] + names:
        c.append(link(name, S + 'Output_GainedFocus', n, B + 'Input_ScreenEnable'))
        c.append(link(name, S + 'Output_LostFocus', n, B + 'Input_ScreenDisable'))
    c += chain(names)
    return blocks, c, names


B, S = 'EntityStructureButton2D_', 'EntityStructureScreen_'


def link(a, out, b, inp):
    return '\t%s%s %s %s%s %s' % (E, a, out, E, b, inp)


def chain(names):
    """up / down between the rows, going round"""
    c = []
    for k, n in enumerate(names):
        c.append(link(n, B + 'Output_Down', names[(k + 1) % len(names)], B + 'Input_SetFocus'))
        c.append(link(n, B + 'Output_Up', names[(k - 1) % len(names)], B + 'Input_SetFocus'))
    return c


def patch(text):
    if E + 'StructureScreen_OptionsVideo' in text:
        return text                                     # already there
    nl = '\r\n' if '\r\n' in text else '\n'
    snd, ctl, rec, cre = (get(text, 'StructureButton2D_OP_' + n) for n in ('Sound', 'Controls', 'Records', 'Credits'))
    look_a, look_b = frame_lines(snd), frame_lines(ctl)
    # OPTIONS: Video under Sound; six rows now, so Sound .. Credits closer together on the GameCube layout
    # (m_fGameCubeTranslationY; 50 apart before, 43 now, so Credits stays above the button hints)
    video = rename(ctl, 'StructureButton2D_OP_Controls', 'StructureButton2D_OP_Video')
    video = set_field(video, 'LocalisedText m_nStringValue', '"%s"' % ENTRY)
    order = [('Sound', snd, look_a), ('Video', video, look_b), ('Controls', ctl, look_a), ('Records', rec, look_b),
             ('Credits', cre, look_a)]
    new = {}
    for k, (name, blk, look) in enumerate(order):
        b = set_xy(blk, y=-188.757477 - 60.0 * k)
        b = set_field(b, 'fp32 m_fGameCubeTranslationY', '%f' % (-171.0 - 43.0 * k))
        new[name] = with_frames(b, look)
    video = new.pop('Video')
    for name in new:
        s, e = block(text, 'StructureButton2D_OP_' + name)
        text = text[:s] + new[name] + text[e:]
    # CONTROLS: vibration moved up, then Keyboard, Controller, Reset to Defaults (rows like the vibration toggle)
    vib = get(text, 'StructureButton2D_OPC_Vibration')
    vib_new = set_xy(vib, y=-150.0)
    ctl_rows, ctl_names = [], []
    for k, (rtag, tid) in enumerate(CTL_ROWS):
        n = 'StructureButton2D_OPC_' + rtag
        r = rename(vib, 'StructureButton2D_OPC_Vibration', n)
        r = drop_field(drop_field(r, 'enum m_uVariableType'), 'LocalisedText m_nStringValueOption')
        r = drop_field(r, 'TSEBool m_bSetFocusOnEnable')
        r = set_field(r, 'LocalisedText m_nStringValue', '"%s"' % tid)
        r = set_xy(r, y=-150.0 - 55.0 * (k + 1))
        r = with_frames(r, look_b if k % 2 == 0 else look_a)
        ctl_rows.append(r)
        ctl_names.append(n)
    s0, e0 = block(text, 'StructureButton2D_OPC_Vibration')
    text = text[:s0] + vib_new + text[e0:]
    added, c = [video] + ctl_rows, []
    # the new screens
    banner = (VIDEO_BG_TOP, -(-len(ROWS) * int(VIDEO_STEP) // int(VIDEO_BG_STEP)), VIDEO_BG_STEP, VIDEO_HORN_DY)   # (pieces: the rows' height)
    for args, kw in ((('StructureScreen_OptionsVideo', 'OPV', TITLE, [], SCREEN_X, VIDEO_Y0, VIDEO_STEP, True, HELP), {}),   # (rows: port-drawn, port/runtime/ui_page.c)
                     (('StructureScreen_OptionsRemap', 'OPR', KB_TITLE, [], SCREEN_X - 400.0, -135.0, 44.0, True, REMAP_HELP), {})):   # (rows: the port draws them - the front end has no room for REMAP_ROWS)
        blocks, conns, _ = screen(text, *args, **kw)
        added += blocks
        c += conns
    end = text.index(nl + '}' + nl + 'CONNECTIONS')
    text = text[:end] + nl + nl.join(added) + text[end:]
    # connections
    old_down = link('StructureButton2D_OP_Sound', B + 'Output_Down', 'StructureButton2D_OP_Controls', B + 'Input_SetFocus')
    old_up = link('StructureButton2D_OP_Controls', B + 'Output_Up', 'StructureButton2D_OP_Sound', B + 'Input_SetFocus')
    for old in (old_down, old_up):
        if old not in text:
            raise ValueError('structure.ent: connection not found: %s' % old.strip())
    text = text.replace(old_down, old_down.replace('OP_Controls', 'OP_Video'))
    text = text.replace(old_up, old_up.replace('OP_Sound', 'OP_Video'))
    c.append(link('StructureButton2D_OP_Video', B + 'Output_Up', 'StructureButton2D_OP_Sound', B + 'Input_SetFocus'))
    c.append(link('StructureButton2D_OP_Video', B + 'Output_Down', 'StructureButton2D_OP_Controls', B + 'Input_SetFocus'))
    c.append(link('StructureScreen_Options', S + 'Output_GainedFocus', 'StructureButton2D_OP_Video', B + 'Input_ScreenEnable'))
    c.append(link('StructureScreen_Options', S + 'Output_LostFocus', 'StructureButton2D_OP_Video', B + 'Input_ScreenDisable'))
    c.append(link('StructureButton2D_OP_Video', B + 'Output_Activated', 'StructureScreen_OptionsVideo', S + 'Input_SetFocus'))
    for n in ctl_names:
        c.append(link('StructureScreen_OptionsControls', S + 'Output_GainedFocus', n, B + 'Input_ScreenEnable'))
        c.append(link('StructureScreen_OptionsControls', S + 'Output_LostFocus', n, B + 'Input_ScreenDisable'))
    c += chain(['StructureButton2D_OPC_Vibration'] + ctl_names)
    c.append(link('StructureButton2D_OPC_Keyboard', B + 'Output_Activated', 'StructureScreen_OptionsRemap', S + 'Input_SetFocus'))
    end = text.rindex(nl + '}')
    text = text[:end] + nl + nl.join(c) + text[end:]
    return text


# PSP-only entities the GameCube never shows, removed to make room (the front end holds only so many: with the online
# rows on top of the port's other menus it crashed at a screen change - a link to a missing input): the PSP / PC main
# menu (the GameCube starts on StructureScreen_MainMenuSplitScreen) and the PSP list widgets of the online screens
# (their network code is stripped on the GameCube)
PSP_ONLY = ['StructureScreen_MainMenuNetworked', 'StructureButton2D_MM_SinglePlayer', 'StructureButton2D_MM_Multiplayer',
            'StructureButton2D_MM_MAINMENU', 'StructureButton2D_MM_Options', 'StructureButton2D_MM_NetworkedMP',
            'StructureButton2D_OP_ManageProfiles2', 'StructureListSelectorClients_StructureListSelectorClientsOnServer',
            'StructureListSelectorClients_StructureListSelectorClientsOnClient',
            'StructureListSelectorServers_StructureListSelectorServers']


def remove_entity(text, name):
    """an entity's block and every connection to or from it"""
    nl = '\r\n' if '\r\n' in text else '\n'
    s, e = block(text, name)
    if text[e:e + len(nl)] == nl:
        e += len(nl)
    text = text[:s] + text[e:]
    key = E + name + ' '
    return nl.join(l for l in text.split(nl) if key not in l + ' ')


def online_rows(text, screen_name, title_name, title_id, tag, rows, focus):
    """rows on one of the PSP's online screens: buttons made from the vibration toggle, placed under the title, the
    screen's PSP list widget switched off; returns (text, new blocks, connections)"""
    nl = '\r\n' if '\r\n' in text else '\n'
    s, e = block(text, title_name)
    title = text[s:e]
    text = text[:s] + set_field(title, 'LocalisedText m_nStringValue', '"%s"' % title_id) + text[e:]
    x = float(re.search(r'\t\t\t(-?[\d.]+) (-?[\d.]+) -?[\d.]+ 1\.000000', title).group(1))
    vib = get(text, 'StructureButton2D_OPC_Vibration')
    look_a = frame_lines(get(text, 'StructureButton2D_OP_Sound'))
    look_b = frame_lines(get(text, 'StructureButton2D_OP_Controls'))
    blocks, names, c = [], [], []
    for k, (rtag, tid) in enumerate(rows):
        n = 'StructureButton2D_%s_%s' % (tag, rtag)
        r = rename(vib, 'StructureButton2D_OPC_Vibration', n)
        r = drop_field(drop_field(r, 'enum m_uVariableType'), 'LocalisedText m_nStringValueOption')
        r = set_field(r, 'LocalisedText m_nStringValue', '"%s"' % tid)
        r = set_field(r, 'LocalisedText m_nStringValueHelp', '"%s"' % ONLINE_HELP)
        r = drop_field(r, 'TSEBool m_bSetFocusOnEnable')
        if rtag == focus:                                        # the screen's main action has the focus
            r = set_field(r, 'TSEBool m_bSetFocusOnEnable', '1')
        if rtag == 'Type':                                       # the host's LAN / Online switch: arrows
            r = set_field(r, 'TSEBool m_bShowArrows', '1')
        r = set_xy(r, x=x, y=-100.0 - 44.0 * k)
        r = set_field(r, 'fp32 m_fGameCubeTranslationY', '%f' % (-118.0 - 39.0 * k))
        r = with_frames(r, look_a if k % 2 == 0 else look_b)
        blocks.append(r)
        names.append(n)
        c.append(link(screen_name, S + 'Output_GainedFocus', n, B + 'Input_ScreenEnable'))
        c.append(link(screen_name, S + 'Output_LostFocus', n, B + 'Input_ScreenDisable'))
    c += chain(names)
    # the PSP list widget (its network code is stripped on the GameCube): not enabled with the screen
    for l in text.split(nl):
        if l.startswith('\t%s%s %sOutput_' % (E, screen_name, S)) and 'StructureListSelector' in l:
            text = text.replace(l + nl, '', 1)
    return text, blocks, c, names


def patch_multiplayer(text):
    """main menu Multiplayer -> MULTIPLAYER: Local / Host / Join, and the online lobby screens (see MP_ROWS)"""
    if E + 'StructureButton2D_NMP_Local\r' in text or E + 'StructureButton2D_NMP_Local\n' in text:
        return text
    nl = '\r\n' if '\r\n' in text else '\n'
    scr, mm = 'StructureScreen_NetworkedMPType', 'StructureButton2D_MM_Multiplayer1'
    acc = '|_ENTITIES|GameDatabaseAccessor_GameDatabaseAccessor11 EntityGameDatabaseAccessor_Input_RequestMultiPlayer_2Split'
    old = [link(mm, B + 'Output_Activated', 'StructureScreen_SelectRaceMultiplayer', S + 'Input_SetFocus'),
           '\t%s%s %sOutput_Activated %s' % (E, mm, B, acc)]
    for h in ('HostGame', 'JoinGame'):                   # Host / Join's up / down (rewired below; their activations stay)
        n = 'StructureButton2D_NMP_' + h
        for l in text.split(nl):
            if l.startswith('\t%s%s %sOutput_' % (E, n, B)) and 'Output_Activated' not in l and l not in old:
                old.append(l)
    # the PSP's own host / join chain is kept, re-aimed: no server started after the track (lobby first), the
    # host's list widget gone, the host's track / cup / arena -> every player's character select
    nums = 'GameDatabaseAccessor_GameDatabaseAccessor4 EntityGameDatabaseAccessor_Input_Test_NumberOfNetworkedPlayers'
    for g in ('2', '7', '9'):
        o = '\t%sGameDatabaseAccessor_GameDatabaseAccessor%s EntityGameDatabaseAccessor_Output_MultiMode_Server %sNetworkServer_NetworkServer EntityNetworkServer_Input_Start' % (E, g, E)
        if o not in text:
            raise ValueError('structure.ent: connection not found: %s' % o.strip())
        text = text.replace(o, '\t%sGameDatabaseAccessor_GameDatabaseAccessor%s EntityGameDatabaseAccessor_Output_MultiMode_Server %s%s' % (E, g, E, nums), 1)
    old.append(link('StructureListSelectorClients_StructureListSelectorClientsOnServer', 'EntityStructureListSelector_Output_Activated',
                    'NetworkServer_NetworkServer', 'EntityNetworkServer_Input_ClientsConnected'))
    old.append(link('StructureButton2D_NMP_HostGame', B + 'Output_Activated', 'StructureScreen_SelectRaceMultiplayer', S + 'Input_SetFocus'))
    for o in old:
        if o not in text:
            raise ValueError('structure.ent: connection not found: %s' % o.strip())
        text = text.replace(o + nl, '', 1)
    for n in PSP_ONLY:
        text = remove_entity(text, n)
    # the rows: Local made from Host Game; texts, places on the GameCube layout, alternating looks
    host = get(text, 'StructureButton2D_NMP_HostGame')
    join = get(text, 'StructureButton2D_NMP_JoinGame')
    look_a, look_b = frame_lines(host), frame_lines(join)
    rows = {}
    for k, (tag, tid) in enumerate(MP_ROWS):
        n = 'StructureButton2D_NMP_' + tag
        src = join if tag == 'JoinGame' else host
        r = rename(src, 'StructureButton2D_NMP_' + ('JoinGame' if tag == 'JoinGame' else 'HostGame'), n)
        r = set_field(r, 'LocalisedText m_nStringValue', '"%s"' % tid)
        r = set_xy(r, y=-150.0 - 60.0 * k)
        r = set_field(r, 'fp32 m_fGameCubeTranslationY', '%f' % (-160.0 - 50.0 * k))
        r = drop_field(r, 'TSEBool m_bSetFocusOnEnable')
        if k == 0:
            r = set_field(r, 'TSEBool m_bSetFocusOnEnable', '1')
        rows[tag] = with_frames(r, look_a if k % 2 == 0 else look_b)
    for tag in ('HostGame', 'JoinGame'):
        s, e = block(text, 'StructureButton2D_NMP_' + tag)
        text = text[:s] + rows.pop(tag) + text[e:]
    s, e = block(text, 'StructureButton2D_NMP_MULTIPLAYER')
    text = text[:s] + set_field(text[s:e], 'LocalisedText m_nStringValue', '"%s"' % MP_TITLE) + text[e:]
    added = [rows['Local']]
    names = ['StructureButton2D_NMP_' + t for t, _ in MP_ROWS]
    c = [link(mm, B + 'Output_Activated', scr, S + 'Input_SetFocus')]
    c.append(link(scr, S + 'Output_GainedFocus', names[0], B + 'Input_ScreenEnable'))
    c.append(link(scr, S + 'Output_LostFocus', names[0], B + 'Input_ScreenDisable'))
    c += chain(names)
    c.append(link(names[0], B + 'Output_Activated', 'StructureScreen_SelectRaceMultiplayer', S + 'Input_SetFocus'))
    c.append('\t%s%s %sOutput_Activated %s' % (E, names[0], B, acc))
    # the online screens' rows and their actions (the runtime reacts to the rows too: settings.c -> netmgr.c)
    row_names = {}
    for args in ONLINE_SCREENS:
        text, blocks, conns, rn = online_rows(text, *args)
        added += blocks
        c += conns
        row_names[args[3]] = rn
    olh, olc, olj = row_names['OLH'], row_names['OLC'], row_names['OLJ']
    c.append(link(names[1], B + 'Output_Activated', 'NetworkServer_NetworkServer', 'EntityNetworkServer_Input_Start'))   # Host -> the lobby
    c.append(link(olh[5], B + 'Output_Activated', 'StructureScreen_SelectRaceMultiplayer', S + 'Input_SetFocus'))   # Start Game
    c.append(link(olc[5], B + 'Output_Activated', 'NetworkClient_NetworkClient', 'EntityNetworkClient_Input_Stop'))   # Leave
    c.append(link(olc[5], B + 'Output_Activated', 'StructureScreen_NetworkedMPServerConnectingClientsOnClient', S + 'Input_Back'))
    c.append(link(olj[5], B + 'Output_Activated', 'NetworkClient_NetworkClient', 'EntityNetworkClient_Input_Stop'))   # Back
    c.append(link(olj[5], B + 'Output_Activated', 'StructureScreen_NetworkedMPClientSearchingServers', S + 'Input_Back'))
    # the host's LAN / Online switch asks first (user, 2026-11-25): the game's Yes / No box ("tournament in
    # progress"'s, copied) on its own screen over the host lobby; Yes = the runtime switches (netmgr.c), any answer
    # goes back to the lobby
    lobby = get(text, ONLINE_SCREENS[0][0])
    lx = float(re.search(r'\t\t\t(-?[\d.]+) (-?[\d.]+) -?[\d.]+ 1\.000000', lobby).group(1))
    cs, cm = 'StructureScreen_OLConfirm', 'StructureErrorMessage_OLConfirm'
    r = set_xy(rename(get(text, 'StructureScreen_QueryTournamentInProgress'), 'StructureScreen_QueryTournamentInProgress', cs), x=lx)
    r = set_field(r, 'enum m_eAllowBackToThisScreen', 'Skip')           # (Back from the lobby: not into the box)
    m = rename(get(text, 'StructureErrorMessage_StructureErrorMessageTournamentInProgress'),
               'StructureErrorMessage_StructureErrorMessageTournamentInProgress', cm)
    m = set_xy(m, x=lx)
    m = set_field(m, 'LocalisedText m_nStringID', '"%s"' % CONFIRM[0])
    m = set_field(m, 'LocalisedText m_nStringIDYES', '"%s"' % CONFIRM[1])
    m = set_field(m, 'LocalisedText m_nStringIDNO', '"%s"' % CONFIRM[2])
    added += [r, m]
    M = 'EntityStructureErrorMessage_'
    c.append(link(cs, S + 'Output_GainedFocus', cm, M + 'Input_ScreenEnable'))
    c.append(link(cs, S + 'Output_LostFocus', cm, M + 'Input_ScreenDisable'))
    for o in ('Output_Activated', 'Output_LeftPressed', 'Output_RightPressed'):
        c.append(link(olh[4], B + o, cs, S + 'Input_SetFocus'))
    for o in ('Output_YES', 'Output_NO', 'Output_BACK'):      # (not Back: the lobby is skipped going back, popped = closed)
        c.append(link(cm, M + o, ONLINE_SCREENS[0][0], S + 'Input_SetFocus'))
    # AFTER AN ONLINE RACE / CUP / TOURNAMENT (user, 2026-11-25: the group stays, back to the track select with the
    # game mode kept): the front end loads again and its card load's Loaded starts the screens at the main menu (its
    # focus sets single player: not while a session runs, netmgr.c). In the host / client modes the screens are then
    # pushed as the first time, so Back works the same (user, 2026-11-25: leaving between races): the host to
    # Multiplayer, its lobby (skipped going back: its Popped closes the game for everyone), the mode select and that
    # mode's track / cup / arena select (a tournament stays on the mode select); a player to Multiplayer and the
    # client lobby (Leave: back to Multiplayer; the host's character select calls it on, netmgr.c). Accessor B runs
    # after the main menu's link (the card load's start of the screens keeps only the starting screen). An output's
    # links run from the last line up, so B's links are written before the main menu's, each output's in reverse.
    loaded = '\t%sStructureLoadAndSave_StructureLoadAndSave EntityStructureLoadAndSave_Output_Loaded %sGameDatabaseAccessor_GameDatabaseAccessor5 EntityGameDatabaseAccessor_Input_Test_SKU' % (E, E)
    if loaded not in text:
        raise ValueError('structure.ent: connection not found: %s' % loaded.strip())
    G = 'EntityGameDatabaseAccessor_'
    gda = get(text, 'GameDatabaseAccessor_GameDatabaseAccessor5')
    # the client lobby is a screen to go back to (the PSP skipped it): a player's Back from its character select, or
    # the host's (netmgr.c: the client's DisconnectedFromServerWaitingForPlayers below), lands there, not on Multiplayer
    cs0, ce0 = block(text, ONLINE_SCREENS[1][0])
    text = text[:cs0] + drop_field(text[cs0:ce0], 'enum m_eAllowBackToThisScreen') + text[ce0:]
    gb = 'GameDatabaseAccessor_OLReturnB'
    added += [rename(gda, 'GameDatabaseAccessor_GameDatabaseAccessor5', gb)]
    LS = 'StructureLoadAndSave_StructureLoadAndSave', 'EntityStructureLoadAndSave_Output_Loaded'
    srv, cli = G + 'Output_MultiMode_Server', G + 'Output_MultiMode_Client'
    after = [link(LS[0], LS[1], gb, G + 'Input_Test_MultiMode'),
             link(gb, srv, gb, G + 'Input_Test_GameMode'),                                  # (4th)
             link(gb, srv, 'StructureScreen_SelectRaceMultiplayer', S + 'Input_SetFocus'),  # (3rd)
             link(gb, srv, ONLINE_SCREENS[0][0], S + 'Input_SetFocus'),                     # (2nd)
             link(gb, srv, scr, S + 'Input_SetFocus'),                                      # (1st)
             link(gb, cli, ONLINE_SCREENS[1][0], S + 'Input_SetFocus'),
             link(gb, cli, scr, S + 'Input_SetFocus'),
             link(gb, G + 'Output_GameMode_QuickRace', 'StructureScreen_SelectTrack', S + 'Input_SetFocus'),
             link(gb, G + 'Output_GameMode_CupChallenge', 'StructureScreen_SelectCupChallenge', S + 'Input_SetFocus'),
             link(gb, G + 'Output_GameMode_Battle', 'StructureScreen_SelectBattleArena', S + 'Input_SetFocus')]
    text = text.replace(loaded, nl.join(after) + nl + loaded, 1)   # (an output's links run last line first)
    # the host back from its character select: the players back from theirs to their lobby (netmgr.c fires the
    # client's DisconnectedFromServerWaitingForPlayers, unused on the GameCube; an accessor picks the players' screen)
    gk = 'GameDatabaseAccessor_OLBack'
    added.append(rename(gda, 'GameDatabaseAccessor_GameDatabaseAccessor5', gk))
    c.append(link('NetworkClient_NetworkClient', 'EntityNetworkClient_Output_DisconnectedFromServerWaitingForPlayers', gk, G + 'Input_Test_NumberOfNetworkedPlayers'))
    for k in (2, 3, 4):
        c.append(link(gk, G + 'Output_%dNetworkedPlayers' % k, 'StructureScreen_CharacterSelect%d' % k, S + 'Input_Back'))
        # (a Back pops the character select without its LostFocus: its sync's Stop then too - the host's tells netmgr.c)
        c.append(link('StructureScreen_CharacterSelect%d' % k, S + 'Output_Popped', 'NetworkCharacterProfileSync_%dPlayer' % k,
                      'EntityNetworkCharacterProfileSync_Input_Stop'))
    # every player left the host's session (netmgr.c fires the server's ClientDisconnected, unused here): after the
    # game's own PopToRoot (the main menu), Multiplayer and the host lobby again
    pop = '	%sNetworkServer_NetworkServer EntityNetworkServer_Output_ClientDisconnected %sStructureController_StructureController EntityStructureController_Input_PopToRoot' % (E, E)
    if pop not in text:
        raise ValueError('structure.ent: connection not found: %s' % pop.strip())
    D = 'NetworkServer_NetworkServer', 'EntityNetworkServer_Output_ClientDisconnected'
    text = text.replace(pop, nl.join([link(D[0], D[1], ONLINE_SCREENS[0][0], S + 'Input_SetFocus'),
                                      link(D[0], D[1], scr, S + 'Input_SetFocus')]) + nl + pop, 1)
    end = text.index(nl + '}' + nl + 'CONNECTIONS')
    text = text[:end] + nl + nl.join(added) + text[end:]
    end = text.rindex(nl + '}')
    return text[:end] + nl + nl.join(c) + text[end:]


# THE PAUSE MENU (common/levels/pause/pause.ent, a level of its own; user 2026-11-26: "the remap settings and video
# settings should be accessible during a race when paused"): its OPTIONS gets Video between Sound and Controls, its
# controller screen gets Remap Controls and Reset to Defaults under Vibration; Video and Remap Controls open screens
# with only their titles (the front end's title ids), which the port draws over as in the front end (ui.c / ui_page.c).
PAUSE_X_VIDEO, PAUSE_X_REMAP = -625.0, -712.0                      # the new screens (each further left, as the game's)
PAUSE_Y0, PAUSE_STEP = -170.0, 60.0                                # the rows of both screens (as Resume .. Quit)


def patch_pause(text):
    if E + 'StructureScreen_PauseVideo' in text:
        return text
    nl = '\r\n' if '\r\n' in text else '\n'
    snd, ctl = get(text, 'StructureButton2D_OPSound'), get(text, 'StructureButton2D_OPController')
    look_a, look_b = frame_lines(snd), frame_lines(ctl)
    added, c = [], []
    # OPTIONS: Sound, Video, Controls
    video = rename(ctl, 'StructureButton2D_OPController', 'StructureButton2D_OPVideo')
    video = set_field(video, 'LocalisedText m_nStringValue', '"%s"' % ENTRY)
    # (60 apart, as the pause menu's own rows: Sound -197 .. Controls -286 before; user 2026-11-26: "too spaced out")
    video = with_frames(set_xy(video, y=PAUSE_Y0 - PAUSE_STEP), look_b)
    ctl_new = with_frames(set_xy(ctl, y=PAUSE_Y0 - 2 * PAUSE_STEP), look_a)
    for n, b in (('StructureButton2D_OPController', ctl_new), ('StructureButton2D_OPSound', set_xy(snd, y=PAUSE_Y0))):
        s, e = block(text, n)
        text = text[:s] + b + text[e:]
    added.append(video)
    # CONTROLS: Vibration, Remap Controls, Reset to Defaults
    vib = get(text, 'StructureButton2D_OPTIONSControllerVibrationOn')
    vib_y = PAUSE_Y0
    s, e = block(text, 'StructureButton2D_OPTIONSControllerVibrationOn')
    text = text[:s] + set_xy(vib, y=vib_y) + text[e:]
    vlook = frame_lines(vib)
    names = []
    for k, (rtag, tid) in enumerate(CTL_ROWS):
        n = 'StructureButton2D_PC_' + rtag
        r = rename(vib, 'StructureButton2D_OPTIONSControllerVibrationOn', n)
        r = drop_field(drop_field(r, 'enum m_uVariableType'), 'LocalisedText m_nStringValueOption')
        r = drop_field(r, 'TSEBool m_bSetFocusOnEnable')
        r = set_field(r, 'LocalisedText m_nStringValue', '"%s"' % tid)
        r = with_frames(set_xy(r, y=vib_y - PAUSE_STEP * (k + 1)), look_b if k % 2 == 0 else vlook)
        added.append(r)
        names.append(n)
    # the two port-drawn screens: a screen and its title (copies of the sound screen's)
    sscr, stit = get(text, 'StructureScreen_OptionsSound'), get(text, 'StructureButton2D_OPTIONSSound')
    for scr_name, tag, title_id, x in (('StructureScreen_PauseVideo', 'PV', TITLE, PAUSE_X_VIDEO),
                                       ('StructureScreen_PauseRemap', 'PR', KB_TITLE, PAUSE_X_REMAP)):
        tn = 'StructureButton2D_%s_TITLE' % tag
        added.append(set_xy(rename(sscr, 'StructureScreen_OptionsSound', scr_name), x=x))
        added.append(set_field(set_xy(rename(stit, 'StructureButton2D_OPTIONSSound', tn), x=x),
                               'LocalisedText m_nStringValue', '"%s"' % title_id))
        c.append(link(scr_name, S + 'Output_GainedFocus', tn, B + 'Input_ScreenEnable'))
        c.append(link(scr_name, S + 'Output_LostFocus', tn, B + 'Input_ScreenDisable'))
    end = text.index(nl + '}' + nl + 'CONNECTIONS')
    text = text[:end] + nl + nl.join(added) + text[end:]
    # connections: Sound <-> Video <-> Controls (going round), the new rows on their screens, what they open
    for old in (link('StructureButton2D_OPSound', B + 'Output_Down', 'StructureButton2D_OPController', B + 'Input_SetFocus'),
                link('StructureButton2D_OPController', B + 'Output_Up', 'StructureButton2D_OPSound', B + 'Input_SetFocus')):
        if old not in text:
            raise ValueError('pause.ent: connection not found: %s' % old.strip())
    text = text.replace(link('StructureButton2D_OPSound', B + 'Output_Down', 'StructureButton2D_OPController', B + 'Input_SetFocus'),
                        link('StructureButton2D_OPSound', B + 'Output_Down', 'StructureButton2D_OPVideo', B + 'Input_SetFocus'))
    text = text.replace(link('StructureButton2D_OPController', B + 'Output_Up', 'StructureButton2D_OPSound', B + 'Input_SetFocus'),
                        link('StructureButton2D_OPController', B + 'Output_Up', 'StructureButton2D_OPVideo', B + 'Input_SetFocus'))
    c.append(link('StructureButton2D_OPVideo', B + 'Output_Up', 'StructureButton2D_OPSound', B + 'Input_SetFocus'))
    c.append(link('StructureButton2D_OPVideo', B + 'Output_Down', 'StructureButton2D_OPController', B + 'Input_SetFocus'))
    c.append(link('StructureScreen_Options', S + 'Output_GainedFocus', 'StructureButton2D_OPVideo', B + 'Input_ScreenEnable'))
    c.append(link('StructureScreen_Options', S + 'Output_LostFocus', 'StructureButton2D_OPVideo', B + 'Input_ScreenDisable'))
    c.append(link('StructureButton2D_OPVideo', B + 'Output_Activated', 'StructureScreen_PauseVideo', S + 'Input_SetFocus'))
    for n in names:
        c.append(link('StructureScreen_OptionsController', S + 'Output_GainedFocus', n, B + 'Input_ScreenEnable'))
        c.append(link('StructureScreen_OptionsController', S + 'Output_LostFocus', n, B + 'Input_ScreenDisable'))
    c += chain(['StructureButton2D_OPTIONSControllerVibrationOn'] + names)
    c.append(link('StructureButton2D_PC_Keyboard', B + 'Output_Activated', 'StructureScreen_PauseRemap', S + 'Input_SetFocus'))
    end = text.rindex(nl + '}')
    return text[:end] + nl + nl.join(c) + text[end:]


def install(P, log=print, online=True):
    """online=False (the player build, tools/make_patcher.py): Multiplayer stays the game's own (no Local / LAN /
    Host / Join screen)."""
    path = 'common/levels/structure/structure.ent'
    d = P.get(path).decode('latin1')
    out = patch(d)
    if online:
        out = patch_multiplayer(out)
    if out != d:
        P.put(path, out.encode('latin1'))
        P.sync_copies(path)
        log('port menus: Options > Video, Controls > Keyboard / Controller / Reset' +
            (', Multiplayer > Local / LAN / Host / Join' if online else ''))
    path = 'common/levels/pause/pause.ent'
    d = P.get(path).decode('latin1')
    out = patch_pause(d)
    if out != d:
        P.put(path, out.encode('latin1'))
        P.sync_copies(path)
        log('port menus: pause > Options > Video, Controls > Remap Controls / Reset')


if __name__ == '__main__':
    src = open(sys.argv[1], 'rb').read().decode('latin1')
    open(sys.argv[2], 'wb').write(patch_multiplayer(patch(src)).encode('latin1'))
