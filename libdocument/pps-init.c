// SPDX-License-Identifier: LGPL-2.1-or-later
/* this file is part of papers, a gnome document viewer
 *
 * Copyright © 2009 Christian Persch
 */

#include <config.h>

#include <glib.h>
#include <glib/gi18n-lib.h>

#ifdef G_OS_WIN32
#include <windows.h>
#endif

#include "pps-document-factory.h"
#include "pps-file-helpers.h"
#include "pps-init.h"
#include "pps-xmp.h"

static int pps_init_count;

/**
 * pps_init:
 *
 * Initializes the papers document library, and binds the papers
 * gettext domain.
 *
 * You must call this before calling any other function in the papers
 * document library.
 *
 * Returns: %TRUE if any backends were found; %FALSE otherwise
 */
gboolean
pps_init (void)
{
	static gboolean have_backends;

	if (pps_init_count++ > 0)
		return have_backends;

#ifdef G_OS_WIN32
	wchar_t module_path[MAX_PATH];
	if (GetModuleFileNameW (NULL, module_path, MAX_PATH)) {
		wchar_t *last_slash = wcsrchr (module_path, L'\\');
		if (last_slash) {
			*last_slash = L'\0';
			SetDllDirectoryW (module_path);
		}
	}
#endif

	/* set up translation catalog */
#ifdef G_OS_WIN32
	{
		g_autofree gchar *inst_dir = g_win32_get_package_installation_directory_of_module (NULL);
		g_autofree gchar *locale_dir = inst_dir ? g_build_filename (inst_dir, "share", "locale", NULL) : NULL;
		bindtextdomain (GETTEXT_PACKAGE, locale_dir ? locale_dir : PPS_LOCALEDIR);
	}
#else
	bindtextdomain (GETTEXT_PACKAGE, PPS_LOCALEDIR);
#endif
	bind_textdomain_codeset (GETTEXT_PACKAGE, "UTF-8");

	if (g_file_test (EXTRA_GDK_PIXBUF_LOADERS_DIR, G_FILE_TEST_IS_DIR))
		gdk_pixbuf_init_modules (EXTRA_GDK_PIXBUF_LOADERS_DIR, NULL);
	_pps_file_helpers_init ();
	have_backends = _pps_document_factory_init ();

	return have_backends;
}

/**
 * pps_shutdown:
 *
 * Shuts the papers document library down.
 */
void
pps_shutdown (void)
{
	g_assert (_pps_is_initialized ());

	if (--pps_init_count > 0)
		return;

	_pps_xmp_shutdown ();
	_pps_document_factory_shutdown ();
	_pps_file_helpers_shutdown ();
}

/*
 * _pps_is_initialized:
 *
 * Returns: %TRUE if the papers document library has been initialized
 */
gboolean
_pps_is_initialized (void)
{
	return pps_init_count > 0;
}
