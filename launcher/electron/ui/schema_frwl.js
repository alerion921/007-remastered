// From Russia with Love's settings as the launcher shows them: all in settings.toml beside 007FRWL.exe (TGP482's
// XboxXBE-Recomp runtime/app/settings.cpp, and the game's options, src/common/game_info.cpp and options.h of
// 007FRWL-XBERecomp). Defaults and ranges are the code's. More in the game: its options menu, and F10.
// pick() is schema.js's.
window.SCHEMA_FRWL = [
    {
        id: 'display', title: 'Display', icon: 'monitor', groups: [
            {
                title: 'Screen', items: [
                    { f: 's', key: 'display_mode', label: 'Display mode', def: 'borderless', options: pick(['fullscreen', 'Fullscreen'], ['borderless', 'Borderless window'], ['windowed', 'Window']) },
                    { f: 's', key: 'resolution', label: 'Resolution', def: '0x0', virtual: true, options: pick(['0x0', 'Desktop'], ['1280x720', '1280 x 720'], ['1600x900', '1600 x 900'], ['1920x1080', '1920 x 1080'], ['2560x1080', '2560 x 1080'], ['2560x1440', '2560 x 1440'], ['3440x1440', '3440 x 1440'], ['3840x2160', '3840 x 2160']) },
                    { f: 's', key: 'renderer', label: 'Renderer', def: 'd3d12', options: pick(['d3d12', 'Direct3D 12'], ['d3d11', 'Direct3D 11'], ['vulkan', 'Vulkan']), help: 'Can also be switched while the game runs.' },
                    { f: 's', key: 'vsync', label: 'Vertical sync', def: true },
                    { f: 's', key: 'fps_cap', label: 'Frame rate cap', def: 60, options: pick([30, '30'], [60, '60'], [1, 'Monitor refresh rate'], [120, '120'], [144, '144'], [240, '240'], [0, 'Unlimited']) },
                    { f: 's', key: 'hdr_output', label: 'HDR output', def: true, help: 'HDR10 on a display with Windows HDR turned on.' },
                    { f: 's', key: 'fps_counter', label: 'Frame counter', def: false },
                ],
            },
        ],
    },
    {
        id: 'graphics', title: 'Graphics', icon: 'chip', groups: [
            {
                title: 'Quality', items: [
                    { f: 's', key: 'render_percent', label: 'Render scale', def: 100, type: 'range', min: 20, max: 200, step: 5, unit: '%' },
                    { f: 's', key: 'fov', label: 'Field of view', def: 65, type: 'range', min: 45, max: 140, step: 1, unit: '°', help: 'Horizontal, on a 4:3 frame; 65 is the game\'s.' },
                    { f: 's', key: 'anisotropic_filtering', label: 'Texture filtering', def: 0, options: pick([0, 'As the game asks'], [2, '2x'], [4, '4x'], [8, '8x'], [16, '16x']) },
                    { f: 's', key: 'msaa', label: 'MSAA', def: 0, options: pick([0, 'Off'], [2, '2x'], [4, '4x'], [8, '8x']) },
                    { f: 's', key: 'smaa', label: 'SMAA', def: false, help: 'Over the whole frame; combines with MSAA.' },
                    { f: 's', key: 'ambient_occlusion', label: 'Ambient occlusion', def: 0, options: pick([0, 'Off'], [1, 'SSAO'], [2, 'GTAO']) },
                    { f: 's', key: 'draw_distance', label: 'Draw distance', def: 1, options: pick([1, 'The game\'s'], [2, '2x'], [4, '4x'], [8, '8x']) },
                ],
            },
        ],
    },
    {
        id: 'game', title: 'Game', icon: 'palette', groups: [
            {
                title: 'Game', items: [
                    { f: 's', key: 'skip_intros', label: 'Skip intro logos', def: false },
                    { f: 's', key: 'skippable_cutscenes', label: 'Skippable cutscenes', def: false, help: 'Escape or Start ends an in-game cutscene.' },
                    { f: 's', key: 'autosave', label: 'Autosave', def: false, help: 'Saves at the end of every level.' },
                    { f: 's', key: 'persistent_bodies', label: 'Persistent bodies', def: false, help: 'Defeated enemies and what they drop stay.' },
                    { f: 's', key: 'inventory_pause', label: 'Pause in the inventory', def: true },
                ],
            },
        ],
    },
    {
        id: 'controls', title: 'Controls', icon: 'pad', groups: [
            {
                title: 'Mouse and keyboard', items: [
                    { f: 's', key: 'free_aim', label: 'Free aim', def: false, help: 'Holding aim with any gun gives the rocket launcher\'s over-the-shoulder aim instead of a lock-on.' },
                    { f: 's', key: 'invert_mouse', label: 'Invert mouse Y', def: false },
                ],
            },
        ],
        note: 'Sensitivity, key bindings and the controller: in the game\'s options menu, or F10.',
    },
];
