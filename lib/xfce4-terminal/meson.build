soname = 'libvte-2.91.so.0'
renderer = silkvte_build / 'src' / soname
pc = silkvte_build / 'meson-uninstalled/vte-2.91-uninstalled.pc'
if not fs.is_file(renderer) or not fs.is_file(pc)
  error('Build SilkVTE with GTK3 enabled first: ' + silkvte_build)
endif
silkvte_source = run_command('pkg-config', '--variable=srcdir', pc, check: true).stdout().strip()
if not fs.is_file(silkvte_source / 'src/silkvte-version.h')
  error('Not a SilkVTE build: ' + silkvte_build)
endif

# Link the stable SONAME, not its current versioned target. Both the loader
# and Update Terminal follow this link across independent renderer rebuilds.
selection_vte = custom_target('local-silkvte',
  output: soname,
  command: [find_program('ln'), '-sfn', renderer, '@OUTPUT@'],
)
vte = declare_dependency(
  include_directories: include_directories(
    silkvte_build / 'src', silkvte_source / 'src',
    silkvte_build / 'src/vte', silkvte_source / 'src/vte',
  ),
  link_with: selection_vte,
)
message('Following local SilkVTE: ' + renderer)

# A staged package must never point into the developer's home directory.
install_data(renderer, install_dir: get_option('libdir') / 'xfce4-terminal', follow_symlinks: true)
