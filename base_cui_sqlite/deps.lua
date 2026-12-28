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
    {
        'https://sqlite.org/2026/sqlite-amalgamation-3530300.zip',
        subdir = '',
        flatten = true,
        files = { 'sqlite3.c', 'sqlite3.h' },
    },
    {
        'timwmillard/cbase',
        name = 'cbase-tool',
        dir = '.',
        subdir = '',
        flatten = false,
        files = {
            'tool/embedc/embedc.c',
            'tool/embedc/CMakeLists.txt',
            'tool/sql2c/sql2c.c',
            'tool/sql2c/CMakeLists.txt',
        },
    },
}
