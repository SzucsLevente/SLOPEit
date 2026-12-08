# Generated protocol code. wlroots' public headers include some generated
# server headers by name, so those must be generated here too.
wayland_scanner = find_program('wayland-scanner', native : true)
wl_protocols_dir = dependency('wayland-protocols').get_variable('pkgdatadir')

server_protocols = {
  'xdg-shell' : wl_protocols_dir / 'stable/xdg-shell/xdg-shell.xml',
  'wlr-layer-shell-unstable-v1' : files('wlr-layer-shell-unstable-v1.xml')[0],
  'cursor-shape-v1' : wl_protocols_dir / 'staging/cursor-shape/cursor-shape-v1.xml',
  'pointer-constraints-unstable-v1' : wl_protocols_dir / 'unstable/pointer-constraints/pointer-constraints-unstable-v1.xml',
  'tablet-v2' : wl_protocols_dir / 'stable/tablet/tablet-v2.xml',
  'strata-shell-v1' : files('strata-shell-v1.xml')[0],
}
protocol_headers = []
foreach name, xml : server_protocols
  protocol_headers += custom_target(name + '-server-header',
    input : xml, output : name + '-protocol.h',
    command : [wayland_scanner, 'server-header', '@INPUT@', '@OUTPUT@'])
endforeach

strata_shell_code = custom_target('strata-shell-v1-code',
  input : 'strata-shell-v1.xml', output : 'strata-shell-v1-protocol.c',
  command : [wayland_scanner, 'private-code', '@INPUT@', '@OUTPUT@'])
strata_shell_client_header = custom_target('strata-shell-v1-client-header',
  input : 'strata-shell-v1.xml', output : 'strata-shell-v1-client-protocol.h',
  command : [wayland_scanner, 'client-header', '@INPUT@', '@OUTPUT@'])

# Client side, for strata-shell, strata-lock and strata-greet. The layer-shell
# and cursor-shape XML reference xdg-shell and tablet-v2 types, so those are
# generated too.
client_protocols = {
  'xdg-shell' : wl_protocols_dir / 'stable/xdg-shell/xdg-shell.xml',
  'wlr-layer-shell-unstable-v1' : files('wlr-layer-shell-unstable-v1.xml')[0],
  'ext-session-lock-v1' : wl_protocols_dir / 'staging/ext-session-lock/ext-session-lock-v1.xml',
  'cursor-shape-v1' : wl_protocols_dir / 'staging/cursor-shape/cursor-shape-v1.xml',
  'tablet-v2' : wl_protocols_dir / 'stable/tablet/tablet-v2.xml',
  'ext-idle-notify-v1' : wl_protocols_dir / 'staging/ext-idle-notify/ext-idle-notify-v1.xml',
}
client_protocol_sources = []
client_protocol_headers = []
foreach name, xml : client_protocols
  hdr = custom_target(name + '-client-header',
    input : xml, output : name + '-client-protocol.h',
    command : [wayland_scanner, 'client-header', '@INPUT@', '@OUTPUT@'])
  client_protocol_sources += hdr
  client_protocol_headers += hdr
  client_protocol_sources += custom_target(name + '-client-code',
    input : xml, output : name + '-protocol.c',
    command : [wayland_scanner, 'private-code', '@INPUT@', '@OUTPUT@'])
endforeach
client_protocol_sources += [strata_shell_client_header, strata_shell_code]
client_protocol_headers += [strata_shell_client_header]
