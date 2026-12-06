extern table_t lib_filesystem_stdio_exports[];
extern table_t lib_ref_soft_exports[];
extern table_t lib_menu_exports[];
extern table_t lib_client_exports[];
extern table_t lib_server_exports[];

static table_t libs[] = {
    { "filesystem_stdio", lib_filesystem_stdio_exports },
    { "ref_soft", lib_ref_soft_exports },
    { "menu", lib_menu_exports },
    { "client", lib_client_exports },
    { "server", lib_server_exports },
    { NULL, NULL }
};
