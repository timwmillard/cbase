return {
    config = {
        dir = 'deps',
    },
    {
        'timwmillard/cbase',
        subdir = '',
        flatten = true,
        files = { 'lib/base.h' },
    },
    {
        'yappologistic/CUI',
        tag = 'v1.6.0',
        files = {
            'CMakeLists.txt',
            'LICENSE',
            'cmake/**',
            'include/**',
            'src/**',
            'third_party/**',
            'docs/**',
        },
    },
}
