// Shared SDK controls. Omit the other game's mission hooks, network and driving options.
window.SCHEMA_ROGUEAGENT = SCHEMA_AUF.map(page => ({
    ...page,
    groups: page.groups.map(group => ({
        ...group,
        items: group.items.filter(item => page.id !== 'controls' ||
            ['keyboard', 'mouse_look', 'mouse_sensitivity', 'mouse_invert_y'].includes(item.key))
            .map(item => item.key !== 'language' ? item : {
                ...item, options: pick([1, 'English'], [6, 'Italian']),
                help: 'Xbox system language. The disc also provides its own language selection.'
            }),
    })).filter(group => group.items.length),
}));
