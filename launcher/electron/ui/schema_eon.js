// Everything or Nothing's settings as the launcher shows them: all in settings.toml beside the exe (app::Settings in
// that game's sdk/runtime/app/settings.cpp, and its own options, GameInfo::options in src/common/game_info.cpp).
// Defaults and ranges are the code's. pick() is schema.js's.
window.SCHEMA_EON = [
    {
        id: 'display', title: 'Display', icon: 'monitor', groups: [
            {
                title: 'Screen', items: [
                    { f: 's', key: 'display_mode', label: 'Display mode', def: 'borderless', options: pick(['fullscreen', 'Fullscreen'], ['borderless', 'Borderless window'], ['windowed', 'Window']) },
                    { f: 's', key: 'resolution', label: 'Resolution', def: '0x0', virtual: true, options: pick(['0x0', 'Desktop'], ['1280x720', '1280 x 720'], ['1600x900', '1600 x 900'], ['1920x1080', '1920 x 1080'], ['2560x1080', '2560 x 1080'], ['2560x1440', '2560 x 1440'], ['3440x1440', '3440 x 1440'], ['3840x2160', '3840 x 2160']) },
                    { f: 's', key: 'monitor', label: 'Monitor', def: 0, type: 'int', min: 0, max: 8, help: '0 is the primary display, 1 and up the others.' },
                    { f: 's', key: 'aspect', label: 'Aspect ratio', def: 'auto', restart: true, options: pick(['auto', 'From the screen\'s shape'], ['4:3', '4:3'], ['16:9', '16:9 (widescreen)'], ['screen', 'Fill the screen (ultrawide)']) },
                    { f: 's', key: 'renderer', label: 'Renderer', def: 'd3d12', restart: true, options: pick(['d3d12', 'Direct3D 12'], ['d3d11', 'Direct3D 11']) },
                    { f: 's', key: 'vsync', label: 'Vertical sync', def: true },
                    { f: 's', key: 'low_latency', label: 'Low latency', def: false, restart: true, help: 'Holds one frame in the swap chain.' },
                    { f: 's', key: 'fps_cap', label: 'Frame rate cap', def: 60, options: pick([30, '30'], [60, '60'], [120, '120'], [144, '144'], [240, '240'], [0, 'Unlimited']) },
                    { f: 's', key: 'pause_unfocused', label: 'Pause in background', def: false, help: 'Pause and mute when the window is not in front.' },
                    { f: 's', key: 'show_fps', label: 'Frame counter', def: false },
                ],
            },
        ],
    },
    {
        id: 'graphics', title: 'Graphics', icon: 'chip', groups: [
            {
                title: 'Quality', items: [
                    { f: 's', key: 'render_percent', label: 'Render scale', def: 100, type: 'range', min: 25, max: 200, step: 5, unit: '%' },
                    { f: 's', key: 'scale_filter', label: 'Scaling filter', def: 0, options: pick([0, 'Smooth (bilinear)'], [1, 'Sharp (Catmull-Rom)']) },
                    { f: 's', key: 'anisotropic_filtering', label: 'Texture filtering', def: 0, options: pick([0, 'As the game asks'], [2, '2x'], [4, '4x'], [8, '8x'], [16, '16x']) },
                    { f: 's', key: 'msaa', label: 'MSAA', def: 'off', options: pick(['off', 'Off'], ['msaa2', '2x'], ['msaa4', '4x'], ['msaa8', '8x']) },
                    { f: 's', key: 'alpha_coverage', label: 'Smooth fences and leaves', def: false, help: 'With MSAA: alpha tested edges get partial coverage.' },
                    { f: 's', key: 'fxaa', label: 'FXAA', def: false },
                    { f: 's', key: 'smaa', label: 'SMAA', def: false, help: 'In place of FXAA.' },
                    { f: 's', key: 'sharpen', label: 'Sharpening', def: 0, type: 'range', min: 0, max: 100, step: 5, unit: '%' },
                    { f: 's', key: 'world_textures', label: 'Enlarge world textures', def: false, help: 'The 3D scene\'s textures enlarged twice in the background.' },
                    { f: 's', key: 'sharp_2d', label: 'Sharp text and HUD', def: true },
                ],
            },
        ],
    },
    {
        id: 'game', title: 'Game', icon: 'palette', groups: [
            {
                title: 'Game', items: [
                    { f: 's', key: 'skip_intro', label: 'Skip intro movies', def: false, help: 'The THX, MGM and EA logos; at the next start.' },
                    { f: 's', key: 'modern_buttons', label: 'Modern button pictures', def: true, help: 'Today\'s Xbox pad in the prompts (the keys and mouse while playing on the keyboard either way).' },
                    { f: 's', key: 'subtitles', label: 'Subtitles', def: 0, options: pick([0, 'The game\'s setting'], [1, 'Off'], [2, 'On']) },
                    { f: 's', key: 'fov_percent', label: 'Field of view', def: 100, type: 'range', min: 50, max: 150, step: 5, unit: '%', help: 'On foot; 100 is the game\'s. Cutscenes widen too.' },
                    { f: 's', key: 'small_lock_dot', label: 'Small round lock-on dot', def: true },
                    { f: 's', key: 'hide_hud', label: 'Hide the HUD', def: false, help: 'For screenshots.' },
                ],
            },
            {
                title: 'Driving missions', items: [
                    { f: 's', key: 'driving_60fps', label: 'Driving at 60 frames a second', def: true },
                    { f: 's', key: 'slow_motion_blend', label: 'Smooth slow motion', def: true, help: 'Direct3D 12, at 60.' },
                    { f: 's', key: 'high_fps', label: 'High frame rate (experimental)', def: false, help: 'Above 60 with a frame cap over 60: frames drawn between the game\'s steps.' },
                ],
            },
        ],
    },
    {
        id: 'controls', title: 'Controls', icon: 'pad', groups: [
            {
                title: 'Mouse and keyboard', items: [
                    { f: 's', key: 'keyboard', label: 'Keyboard plays as controller 1', def: true },
                    { f: 's', key: 'mouse_look', label: 'Mouse look', def: true },
                    { f: 's', key: 'mouse_sensitivity', label: 'Mouse sensitivity', def: 100, type: 'range', min: 10, max: 400, step: 5, unit: '%' },
                    { f: 's', key: 'mouse_invert_y', label: 'Invert mouse Y', def: false },
                    { f: 's', key: 'free_aim', label: 'Free aim', def: true, help: 'On foot, shots go to a crosshair in the middle of the view; the right mouse button aims.' },
                    { f: 's', key: 'aim_raise', label: 'Aim height', def: 6, type: 'range', min: 0, max: 20, step: 1, unit: '°' },
                    { f: 's', key: 'free_aim_sensitivity', label: 'Sensitivity while aiming', def: 100, type: 'range', min: 10, max: 200, step: 5, unit: '%' },
                    { f: 's', key: 'aim_sensitivity', label: 'Lock-on and scope sensitivity', def: 100, type: 'range', min: 10, max: 400, step: 5, unit: '%' },
                    { f: 's', key: 'camera_follow', label: 'Camera follows movement', def: false },
                ],
            },
            {
                title: 'Wheel (driving missions)', items: [
                    { f: 's', key: 'wheel_range', label: 'Wheel rotation', def: 900, type: 'range', min: 180, max: 2880, step: 10, unit: '°' },
                    { f: 's', key: 'wheel_lock', label: 'Full steering at', def: 360, type: 'range', min: 90, max: 1080, step: 10, unit: '°' },
                    { f: 's', key: 'wheel_deadzone', label: 'Dead zone', def: 0, type: 'range', min: 0, max: 20, step: 1, unit: '%' },
                    { f: 's', key: 'ffb_strength', label: 'Force feedback', def: 70, type: 'range', min: 0, max: 100, step: 5, unit: '%' },
                    { f: 's', key: 'ffb_road', label: 'Road and impacts', def: 50, type: 'range', min: 0, max: 100, step: 5, unit: '%' },
                ],
            },
        ],
        note: 'Keys and pad buttons: in the game, F1.',
    },
];
