/*
This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  

See the GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program; if not, write to the Free Software
Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA  02111-1307, USA.

    
*/

#include "qwsvdef.h"
 

/*
All of Quake's data access is through a hierchal file system, but the contents
of the file system can be transparently merged from several sources.

The "base directory" is the path to the directory holding the quake.exe and
all game directories.  The sys_* files pass this to host_init in
quakeparms_t->basedir.  This can be overridden with the "-basedir" command
line parm to allow code debugging in a different directory.  The base
directory is only used during filesystem initialization.

The "game directory" is the first tree on the search path and directory that
all generated files (savegames, screenshots, demos, config files) will be
saved to.  This can be overridden with the "-game" command line parameter.
The game directory can never be changed while quake is executing.  This is a
precaution against having a malicious server instruct clients to write files
over areas they shouldn't.
*/

typedef enum
{
	FS_LOAD_NONE     = 1,
	FS_LOAD_FILE_PAK = 2,
	FS_LOAD_FROM_PAKLST = 32,
	FS_LOAD_FILE_ALL = FS_LOAD_FILE_PAK | FS_LOAD_FROM_PAKLST
} FS_Load_File_Types;

/*
=============================================================================

VARIABLES

=============================================================================
*/

// WARNING: if you add some FS related global variable
// then made appropriate change to FS_ShutDown() too, if required.

static char		fs_basedir[MAX_OSPATH];		// c:/quake

char			fs_gamedir[MAX_OSPATH];		// c:/quake/qw
char			com_gamedirfile[MAX_QPATH];	// qw tf ctf and etc. In other words single dir name without path

static searchpath_t	*fs_searchpaths = NULL;
static searchpath_t	*fs_base_searchpaths = NULL;	// without gamedirs

hashtable_t		*filesystemhash = NULL;
qbool			filesystemchanged = true;
int				fs_hash_dups = 0;
int				fs_hash_files = 0;

static void OnChange_fs_cache(cvar_t *var, char *value, qbool *cancel);

cvar_t fs_cache = {"fs_cache", "1", 0, OnChange_fs_cache};

/*
=============================================================================

FORWARD DEFINITION

=============================================================================
*/

static searchpath_t *FS_AddPathHandle(char *probablepath, searchpathfuncs_t *funcs, void *handle, qbool copyprotect, qbool istemporary, FS_Load_File_Types loadstuff);

static void FS_AddGameSearchPath(const char *dir, FS_Load_File_Types loadstuff);
static void FS_ReloadPackFiles_f(void);

/*
=============================================================================

COMMANDS

=============================================================================
*/

/*
============
FS_Path_f

============
*/
static void FS_Path_f (void)
{
	searchpath_t	*search;

	Con_Printf ("Current search path:\n");

	for (search = fs_searchpaths; search ; search = search->next)
	{
		if (search == fs_base_searchpaths)
			Con_Printf ("----------\n");

		search->funcs->PrintPath(search->handle);
	}
}

/*
=============================================================================

FUNCTIONS

=============================================================================
*/

/*
================
FS_GetCleanPath

================
*/
static void FS_NormalizeSlashes(char *path)
{
	for (; *path; ++path) {
		if (*path == '\\') {
			*path = '/';
		}
	}
}

static const char *FS_GetCleanPath(const char *pattern, char *outbuf, int outlen)
{
	if (strchr(pattern, '\\'))
	{
		if (strlcpy(outbuf, pattern, outlen) >= (size_t)outlen) {
			return NULL;
		}
		pattern = outbuf;

		Con_Printf("Warning: \\ characters in filename %s\n", pattern);

		FS_NormalizeSlashes(outbuf);
	}

	if (*pattern == '/' || strstr(pattern, "..") || strstr(pattern, ":"))
		Con_Printf("Error: absolute path in filename %s\n", pattern);
	else
		return pattern;

	return NULL;
}

/*
============
FS_FlushFSHash

Flush FS hash and mark FS as changed,
so FS_FLocateFile() will be forced to call FS_RebuildFSHash().
============
*/
void FS_FlushFSHash(void)
{
	if (filesystemhash)
	{
		Hash_Flush(filesystemhash);
	}

	filesystemchanged = true;
}

static void FS_RefreshFSCache_f(void)
{
	filesystemchanged = true;
}

static void OnChange_fs_cache(cvar_t *var, char *value, qbool *cancel)
{
	if (!var->value && Q_atof(value)) {
		filesystemchanged = true;
	}
}

/*
============
FS_RebuildFSHash

Rebuild FS hash.
============
*/
static void FS_RebuildFSHash(void)
{
	searchpath_t	*search;
	if (!filesystemhash)
	{
		filesystemhash = Hash_InitTable(1024);
	}
	else
	{
		FS_FlushFSHash();
	}

	fs_hash_dups = 0;
	fs_hash_files = 0;

	for (search = fs_searchpaths ; search ; search = search->next)
	{
		search->funcs->BuildHash(search->handle);
	}

	filesystemchanged = false;

	Con_DPrintf("FS_RebuildFSHash: %i unique files, %i duplicates\n", fs_hash_files, fs_hash_dups);
}

/*
============
FS_LocateFile

Finds a file in the search path, optionally using the cache.
FSLF_ReturnType_e selects how the result is returned.
============
*/
static int FS_LocateFile(const char *filename, FSLF_ReturnType_e returntype, flocation_t *loc, qbool use_cache)
{
	int             depth = 0;
	int             len;
	searchpath_t    *search;
	char            cleanpath[MAX_OSPATH];
	void            *pf = NULL;

	filename = FS_GetCleanPath(filename, cleanpath, sizeof(cleanpath));
	if (!filename) {
		goto fail;
	}

	if (use_cache && fs_cache.value) {
		if (filesystemchanged) {
			FS_RebuildFSHash();
		}
		pf = Hash_GetInsensitive(filesystemhash, filename);
		if (!pf) {
			goto fail;
		}
	}

	//
	// search through the path, one element at a time.
	//
	for (search = fs_searchpaths; search; search = search->next) {
		if (search->funcs->FindFile(search->handle, loc, filename, pf)) {
			if (loc) {
				loc->search = search;
				len = loc->len;
			}
			else {
				len = 0;
			}

			goto out;
		}

		// The indexed directory may contain the name with different case.
		// Search the remaining paths using the original spelling.
		if (pf == search->handle && search->funcs == &osfilefuncs) {
			pf = NULL;
		}

		depth += (search->funcs == &osfilefuncs || returntype == FSLFRT_DEPTH_ANYPATH);
	}

fail:
	if (loc)
		loc->search = NULL;
	depth = 0x7fffffff; // NOTE: weird, we return it on fail in some cases, may cause mistakes by user.
	len = -1;

out:
	if (returntype == FSLFRT_IFFOUND) {
		return len != -1;
	}
	else if (returntype == FSLFRT_LENGTH) {
		return len;
	}
	else {
		return depth;
	}
}

int FS_FLocateFile(const char *filename, FSLF_ReturnType_e returntype, flocation_t *loc)
{
	return FS_LocateFile(filename, returntype, loc, true);
}

// internal struct, no point to expose it outside.
typedef struct
{
	searchpathfuncs_t *funcs;
	searchpath_t *parentpath;
	char *parentdesc;
} wildpaks_t;

static int FS_AddPak(char *pathto, char *pakname, searchpath_t *search, searchpathfuncs_t *funcs)
{
	vfsfile_t 		*vfs;
	flocation_t 	loc;
	char 			pakfile[MAX_OSPATH];
	void			*handle;
	char 			*ext;

	ext = COM_FileExtension(pakname);
	if (!funcs) {
		if (strcasecmp(ext, "pak") == 0)
			funcs = &packfilefuncs;
#ifdef WITH_ZIP
		else if (strcasecmp(ext, "pk3") == 0)
			funcs = &zipfilefuncs;
		else if (strcasecmp(ext, "pk4") == 0)
			funcs = &zipfilefuncs;
#endif	// WITH_ZIP
#ifdef DOOMWADS
		else if (strcasecmp(ext, "wad") == 0)
			funcs = &doomwadfilefuncs;
#endif
		else
		{
			Con_Printf("Unknown pak file type");
			return -1;
		}
	}

	/* Check the pak exists */
	if (!search->funcs->FindFile(search->handle, &loc, pakname, NULL))
		return 1;	//not found..

	/* Load the pak file */
	snprintf(pakfile, sizeof(pakfile), "%s%s", pathto, pakname);
	vfs = search->funcs->OpenVFS(search->handle, &loc, "r");
	if (!vfs)
		return -1;
	handle = funcs->OpenNew(vfs, pakfile);
	if (!handle) {
		VFS_CLOSE(vfs);
		return -1;
	}
	snprintf (pakfile, sizeof(pakfile), "%s%s/", pathto, pakname);
	FS_AddPathHandle(pakfile, funcs, handle, true, false, FS_LOAD_FILE_ALL);

	return 0;
}

/*
================
FS_AddWildDataFiles

Add pack files masked by wildcards, e.g. '*.pak' .
That allow add not only packs named like pak0.pak pak1.pak but with random names too.
================
*/
static int FS_AddWildDataFiles (char *descriptor, int size, void *vparam)
{
	wildpaks_t			*param = vparam;
	vfsfile_t			*vfs;
	searchpathfuncs_t	*funcs = param->funcs;
	searchpath_t		*search;
	void 				*pak;
	char				pakfile[MAX_OSPATH];
	flocation_t			loc = {0};

	snprintf (pakfile, sizeof (pakfile), "%s%s", param->parentdesc, descriptor);

	for (search = fs_searchpaths; search; search = search->next)
	{
		if (search->funcs != funcs)
			continue;
		if (!strcasecmp((char*)search->handle, pakfile))	//assumption: first member of structure is a char array
			return true; //already loaded (base paths?)
	}

	search = param->parentpath;

	if (!search->funcs->FindFile(search->handle, &loc, descriptor, NULL))
		return true;	//not found..

	vfs = search->funcs->OpenVFS(search->handle, &loc, "rb");
	if (!vfs)
		return true;
	pak = funcs->OpenNew (vfs, pakfile);
	if (!pak)
	{
		VFS_CLOSE(vfs);
		return true;
	}

	snprintf (pakfile, sizeof (pakfile), "%s%s/", param->parentdesc, descriptor);
	FS_AddPathHandle(pakfile, funcs, pak, true, false, FS_LOAD_FILE_ALL);

	return true;
}

/*
================
FS_AddDataFiles

Load pack files.
================
*/
static void FS_AddDataFiles(char *pathto, searchpath_t *parent, char *extension, searchpathfuncs_t *funcs)
{
	int				i;
	char			pakfile[MAX_OSPATH];
	wildpaks_t wp;
	FILE *pak_lst;

	for (i = 0; ; i++)
	{
		// try lower-case first
		snprintf (pakfile, sizeof(pakfile), "pak%i.%s", i, extension);
		if (FS_AddPak(pathto, pakfile, parent, funcs)) {
			// originals might be PAK0.PAK, try again
			Q_strupr(pakfile);
			if (FS_AddPak(pathto, pakfile, parent, funcs)) {
				break;
			}
		}
	}

	/* VFS-FIXME: Sure there is a better way to do this.... */
	snprintf (pakfile, sizeof (pakfile), "%s/pak.lst", pathto);
	pak_lst = fopen(pakfile, "r");
	if (!pak_lst) {
		snprintf (pakfile, sizeof (pakfile), "*.%s", extension);
		wp.funcs = funcs;
		wp.parentdesc = pathto;
		wp.parentpath = parent;
		parent->funcs->EnumerateFiles(parent->handle, pakfile, FS_AddWildDataFiles, &wp);
	} else {
		fclose(pak_lst);
	}
}

static void FS_AddUserPaks(char *dir, searchpath_t *parent, FS_Load_File_Types loadstuff)
{
	FILE	*f;
	char	pakfile[MAX_OSPATH];
	char	userpak[MAX_OSPATH];

	// add paks listed in paks.lst
	snprintf (pakfile, sizeof (pakfile), "%s/pak.lst", dir);
	f = fopen(pakfile, "r");
	if (f) {
		int len;
		while (1) {
			if (!fgets(userpak, MAX_OSPATH, f))
				break;
			len = strlen(userpak);
			while (len && (userpak[len - 1] == '\n' || userpak[len - 1] == '\r')) {
				userpak[--len] = '\0';
			}
			if (len < 5)
				continue;
			if (!strncasecmp(userpak,"soft",4))
				continue;
			FS_AddPak(dir, userpak, parent, NULL);
		}
		fclose(f);
	}
#ifndef SERVERONLY
	// add userdir.pak
	if (UserdirSet) {
		snprintf (pakfile, sizeof (pakfile), "%s.pak", userdirfile);
		FS_AddPak(dir, pakfile, parent, NULL);
#ifdef WITH_ZIP
		snprintf (pakfile, sizeof (pakfile), "%s.pk3", userdirfile);
		FS_AddPak(dir, pakfile, parent, NULL);
#endif // WITH_ZIP
	}
#endif
}


/*
================
FS_AddPathHandle

Adds searchpath and load pack files in it if requested.
================
*/
static searchpath_t *FS_AddPathHandle(char *probablepath, searchpathfuncs_t *funcs, void *handle, qbool copyprotect, qbool istemporary, FS_Load_File_Types loadstuff)
{
	searchpath_t *search;

	// allocate new search path and init it.
	search = (searchpath_t*)Q_malloc (sizeof(searchpath_t));
	search->copyprotected = copyprotect;
	search->istemporary = istemporary;
	search->handle = handle;
	search->funcs = funcs;

	// link seach path in.
	search->next = fs_searchpaths;
	fs_searchpaths = search;

	// mark file system is changed.
	filesystemchanged = true;

	// add any data files too.
	if (loadstuff & FS_LOAD_FILE_PAK)
		FS_AddDataFiles(probablepath, search, "pak", &packfilefuncs);//q1/hl/h2/q2
	if (loadstuff & FS_LOAD_FROM_PAKLST)
		FS_AddUserPaks(probablepath, search, loadstuff);

	return search;
}

/*
================
FS_AddGameDirectory

Sets com_gamedir, adds the directory to the head of the path,
then loads and adds pak1.pak pak2.pak ...
================
*/
static void FS_AddGameDirectory (char *dir, FS_Load_File_Types loadstuff)
{
	char *p;

	if ((p = strrchr(dir, '/')) != NULL)
		strlcpy (com_gamedirfile, ++p, sizeof (com_gamedirfile));
	else
		strlcpy (com_gamedirfile, dir, sizeof (com_gamedirfile));

	if (fs_gamedir != dir) strlcpy (fs_gamedir, dir, sizeof (fs_gamedir));

	FS_AddGameSearchPath(dir, loadstuff);
}

static void FS_AddGameSearchPath(const char *dir, FS_Load_File_Types loadstuff)
{
	size_t size;
	searchpath_t *search;
	char *p;
	char tmp_path[MAX_OSPATH];

	for (search = fs_searchpaths; search; search = search->next)
	{
		if (search->funcs != &osfilefuncs)
			continue;

		if (!strcasecmp(search->handle, dir))
			return; //already loaded (base paths?)
	}

	// add the directory to the search path
	size = strlen (dir) + 1;
	p = Q_malloc(size);
	strlcpy (p, dir, size);
	snprintf(&tmp_path[0], sizeof(tmp_path), "%s/", dir);
	FS_AddPathHandle (tmp_path, &osfilefuncs, p, false, false, loadstuff);
}

/*
============
FS_SetGamedir

Sets the gamedir and path to a different directory.
That is basically handy wrapper around FS_AddGameDirectory() for "gamedir" command.
============
*/
qbool FS_SetGamedir (char *dir, qbool force)
{
	char path[MAX_OSPATH];
	int length;

	if (dir == NULL || !dir[0]) {
		dir = "qw";
	}

	if (strlen(dir) >= sizeof(com_gamedirfile)) {
		Con_Printf("Gamedir name too long (maximum %d bytes)\n", (int)sizeof(com_gamedirfile) - 1);
		return false;
	}

	if (strstr(dir, "..") || strchr(dir, '/') || strchr(dir, '\\') || strchr(dir, ':'))
	{
		Con_Printf ("Gamedir should be a single filename, not a path\n");
		return false;
	}

	if (!force && !strcmp(com_gamedirfile, dir))
		return true;		// Still the same, unless we forced.

	length = snprintf(path, sizeof(path), "%s/%s", fs_basedir, dir);
	// FS_AddGameDirectory appends a slash when mounting this directory.
	if (length < 0 || length >= (int)sizeof(path) - 1) {
		Con_Printf("Gamedir path too long: %s/%s\n", fs_basedir, dir);
		return false;
	}

	// Free up any current game dir info.
	FS_FlushFSHash();

	// free up any current game dir info
	while (fs_searchpaths != fs_base_searchpaths)
	{
		searchpath_t  *next;

		fs_searchpaths->funcs->ClosePath(fs_searchpaths->handle);
		next = fs_searchpaths->next;
		Q_free (fs_searchpaths);
		fs_searchpaths = next;
	}

	// mark file system is changed.
	filesystemchanged = true;

	// Flush all data, so it will be forced to reload.
// well, mvdsv does not use cache anyway.
//	Cache_Flush ();

	FS_AddGameDirectory(path, FS_LOAD_FILE_ALL);
	return true;
}


/*
================
FS_ReloadPackFiles
================

Called when the client has downloaded a new pak/pk3 file
*/
void FS_ReloadPackFilesFlags(FS_Load_File_Types reloadflags)
{
	searchpath_t	*oldpaths;
	searchpath_t	*oldbase;
	searchpath_t	*next;
	searchpath_t	*reversed = NULL;


	FS_FlushFSHash();

	oldpaths = fs_searchpaths;
	fs_searchpaths = NULL;
	oldbase = fs_base_searchpaths;
	fs_base_searchpaths = NULL;

	// New paths are prepended, so rebuild from lowest to highest priority.
	while (oldpaths) {
		next = oldpaths->next;
		oldpaths->next = reversed;
		reversed = oldpaths;
		oldpaths = next;
	}
	oldpaths = reversed;

	while (oldpaths) {
		next = oldpaths->next;

		if (oldpaths->funcs == &osfilefuncs) {
			FS_AddGameSearchPath(oldpaths->handle, reloadflags);
		}
		// The last base path must already be in the rebuilt list.
		if (oldbase == oldpaths) {
			fs_base_searchpaths = fs_searchpaths;
		}

		oldpaths->funcs->ClosePath(oldpaths->handle);
		Q_free(oldpaths);
		oldpaths = next;
	}

	if (!fs_base_searchpaths)
		fs_base_searchpaths = fs_searchpaths;
}

void FS_UnloadPackFiles(void)
{
	FS_ReloadPackFilesFlags(FS_LOAD_NONE);
}

void FS_ReloadPackFiles(void)
{
	FS_ReloadPackFilesFlags(FS_LOAD_FILE_ALL);
}

static void FS_ReloadPackFiles_f(void)
{
	if (Cmd_Argc() > 2) {
		Con_Printf("Usage: %s [reload flags]\n", Cmd_Argv(0));
		return;
	}
	if (atoi(Cmd_Argv(1))) {
		FS_ReloadPackFilesFlags(atoi(Cmd_Argv(1)));
	}
	else {
		FS_ReloadPackFilesFlags(FS_LOAD_FILE_ALL);
	}
	FS_Path_f();
}

/*
================
FS_InitModule

Add commands and cvars.
================
*/
void FS_InitModule(void)
{
	Cmd_AddCommand ("path", FS_Path_f);
	Cmd_AddCommand("fs_path", FS_Path_f);
	Cmd_AddCommand("fs_restart", FS_ReloadPackFiles_f);
	Cmd_AddCommand("fs_flush", FS_RefreshFSCache_f);
	Cvar_Register(&fs_cache);
}

/*
================
FS_Init

================
*/
void FS_InitEx(void)
{
	int i;
	char *s;

	FS_ShutDown();

	if ((i = COM_CheckParm ("-basedir")) && i < COM_Argc() - 1)
	{
		// -basedir <path>
		// Overrides the system supplied base directory (under id1)
		strlcpy (fs_basedir, COM_Argv(i + 1), sizeof(fs_basedir));
	}
 	else
	{
#if 0 // FIXME: made fs_basedir equal to cwd
		Sys_getcwd(fs_basedir, sizeof(fs_basedir) - 1);
#else
		strlcpy (fs_basedir, ".", sizeof(fs_basedir));
#endif
	}

	// replace backslahes with slashes.
	for (s = fs_basedir; (s = strchr(s, '\\')); s++)
		*s = '/';

	// remove terminating slash if any.
	i = (int)strlen(fs_basedir) - 1;
	if (i >= 0 && fs_basedir[i] == '/')
		fs_basedir[i] = 0;

	// start up with id1 by default
	{
		char path[MAX_OSPATH];

		if (FS_FormatOSPath(path, sizeof(path), "%s/id1", fs_basedir)) {
			if (!COM_FileExists(path)) {
				FS_FormatOSPath(path, sizeof(path), "%s/ID1", fs_basedir);
			}
			FS_AddGameDirectory(path, FS_LOAD_FILE_ALL);
		}
	}
	FS_AddGameDirectory(va("%s/%s", fs_basedir, "qw"),      FS_LOAD_FILE_ALL);

	// any set gamedirs will be freed up to here
	fs_base_searchpaths = fs_searchpaths;

	// the user might want to override default game directory
	if (!(i = COM_CheckParm ("-game")))
		i = COM_CheckParm ("+gamedir");
	if (i && i < COM_Argc() - 1)
	{
		if (!FS_SetGamedir(COM_Argv(i + 1), true)) {
			Sys_Error("Invalid game directory for %s: %s", COM_Argv(i), COM_Argv(i + 1));
		}
		Info_SetValueForStarKey (svs.info, "*gamedir", com_gamedirfile, MAX_SERVERINFO_STRING);
	}
}

/*
================
FS_Init

================
*/
void FS_InitFilesystem( void )
{
	FS_InitModule(); // init commands and variables.
	FS_InitEx();
}

/*
================
FS_ShutDown

================
*/
void FS_ShutDown( void )
{
	// free data
	while (fs_searchpaths)
	{
		searchpath_t  *next = fs_searchpaths->next;
		Q_free (fs_searchpaths); // FIXME: close handles and such!!!
		fs_searchpaths = next;
	}

	// flush all data, so it will be forced to reload
// well, mvdsv does not use cache anyway.
//	Cache_Flush ();

	// reset globals

	fs_base_searchpaths = fs_searchpaths = NULL;

	fs_gamedir[0]		= 0;
	com_gamedirfile[0]	= 0;

	fs_basedir[0]		= 0;

	// FIXME:
//hashtable_t		*filesystemhash = NULL;
//qbool				filesystemchanged = true;
//int				fs_hash_dups = 0;
//int				fs_hash_files = 0;
}

static qbool FS_WriteTargetIsIndexed(const char *fullname, const char *filename)
{
	const bucket_t *entry;
	searchpath_t *search;
	size_t directory_length;

	if (!fs_cache.value || filesystemchanged || !filesystemhash) {
		return false;
	}

	// A case-insensitive match can still be a different file on disk.
	entry = Hash_GetInsensitiveBucket(filesystemhash, filename);
	if (!entry || strcmp(entry->keystring, filename)) {
		return false;
	}

	// fullname was formed by joining the write directory and filename with a slash.
	directory_length = strlen(fullname) - strlen(filename) - 1;
	for (search = fs_searchpaths; search; search = search->next) {
		if (search->funcs == &osfilefuncs && search->handle == entry->data) {
			const char *directory = search->handle;
			size_t length = strlen(directory);

			if (length && directory[length - 1] == '/') {
				length--;
			}
			return length == directory_length && !strncmp(directory, fullname, length);
		}
	}
	return false;
}

static vfsfile_t *FS_OpenGameOS(const char *filename, char *mode)
{
	char fullname[MAX_OSPATH];
	vfsfile_t *vfs;
	if (!FS_FormatOSPath(fullname, sizeof(fullname), "%s/%s/%s", fs_basedir, com_gamedirfile, filename))
		return NULL;

	vfs = VFSOS_Open(fullname, mode);
	if (mode[0] != 'r') {
		if (!vfs && !FS_UnsafeFilename(filename)) {
			FS_CreatePath(fullname);
			vfs = VFSOS_Open(fullname, mode);
		}
		if (vfs && !FS_WriteTargetIsIndexed(fullname, filename))
			filesystemchanged = true;
	}
	return vfs;
}

/*
 * Formats a path to open into out, which holds size bytes, and returns false
 * if the path doesn't fit. A path cut to fit names another file than the one
 * asked for, so it must not be opened.
 */
qbool FS_FormatOSPath(char *out, size_t size, const char *format, ...)
{
	va_list args;
	int len;

	va_start(args, format);
	len = vsnprintf(out, size, format, args);
	va_end(args);

	// where vsnprintf is _vsnprintf, a path that doesn't fit gives -1
	return len >= 0 && (size_t)len < size;
}

/*
================
FS_OpenVFS

This should be how all files are opened.
================
*/
static vfsfile_t *FS_OpenVFSInternal(const char *filename, char *mode, relativeto_t relativeto,
                                   qbool use_cache, const char **search_path)
{
	flocation_t loc;
	vfsfile_t *vfs;
	char cleanname[MAX_OSPATH];

	if (strcmp(mode, "rb") && strcmp(mode, "wb") && strcmp(mode, "ab")) {
		return NULL;
	}

	switch (relativeto) {
	case FS_NONE_OS:
		return VFSOS_Open(filename, mode);

	case FS_GAME_OS:
		filename = FS_GetCleanPath(filename, cleanname, sizeof(cleanname));
		return filename ? FS_OpenGameOS(filename, mode) : NULL;

	case FS_GAME:
		if (mode[0] != 'r') {
			return FS_OpenVFS(filename, mode, FS_GAME_OS);
		}
		if (!FS_LocateFile(filename, FSLFRT_IFFOUND, &loc, use_cache)) {
			return NULL;
		}
		vfs = loc.search->funcs->OpenVFS(loc.search->handle, &loc, mode);
		if (vfs && search_path) {
			*search_path = loc.search->handle;
		}
		return vfs;

	default:
		Sys_Error("FS_OpenVFS: Bad relative path (%i)", relativeto);
		return NULL;
	}
}

vfsfile_t *FS_OpenVFS(const char *filename, char *mode, relativeto_t relativeto)
{
	return FS_OpenVFSInternal(filename, mode, relativeto, true, NULL);
}

//=======================================================================

void VFS_CHECKCALL (struct vfsfile_s *vf, void *fld, char *emsg)
{
	if (!fld)
		Sys_Error("%s", emsg);
}

void VFS_CLOSE (struct vfsfile_s *vf)
{
	assert(vf);
	VFS_CHECKCALL(vf, vf->Close, "VFS_CLOSE");
	vf->Close(vf);
}

unsigned long VFS_TELL (struct vfsfile_s *vf)
{
	assert(vf);
	VFS_CHECKCALL(vf, vf->Tell, "VFS_TELL");
	return vf->Tell(vf);
}

unsigned long VFS_GETLEN (struct vfsfile_s *vf)
{
	assert(vf);
	VFS_CHECKCALL(vf, vf->GetLen, "VFS_GETLEN");
	return vf->GetLen(vf);
}

/**
 * VFS_SEEK() reposition a stream
 * If whence is set to SEEK_SET, SEEK_CUR, or SEEK_END, the offset  is
 * relative to the  start of the file, the current position indicator, or
 * end-of-file, respectively.
 * Return Value
 * Upon successful completion, VFS_SEEK(), returns 0. 
 * Otherwise, -1 is returned
 */
int VFS_SEEK (struct vfsfile_s *vf, unsigned long pos, int whence)
{
	assert(vf);
	VFS_CHECKCALL(vf, vf->Seek, "VFS_SEEK");
	return vf->Seek(vf, pos, whence);
}

int VFS_READ (struct vfsfile_s *vf, void *buffer, int bytestoread, vfserrno_t *err)
{
	assert(vf);
	VFS_CHECKCALL(vf, vf->ReadBytes, "VFS_READ");
	return vf->ReadBytes(vf, buffer, bytestoread, err);
}

int VFS_WRITE (struct vfsfile_s *vf, const void *buffer, int bytestowrite)
{
	assert(vf);
	VFS_CHECKCALL(vf, vf->WriteBytes, "VFS_WRITE");
	return vf->WriteBytes(vf, buffer, bytestowrite);
}

void VFS_FLUSH (struct vfsfile_s *vf)
{
	assert(vf);
	if(vf->Flush)
		vf->Flush(vf);
}

// return null terminated string
char *VFS_GETS(struct vfsfile_s *vf, char *buffer, int buflen)
{
	char in;
	char *out = buffer;
	int len = buflen-1;

	assert(vf);
	VFS_CHECKCALL(vf, vf->ReadBytes, "VFS_GETS");

//	if (len == 0)
//		return NULL;

// FIXME: I am not sure how to handle this better
	if (len <= 0)
		Sys_Error("VFS_GETS: len <= 0");

	while (len > 0)
	{
		if (!VFS_READ(vf, &in, 1, NULL))
		{
			if (len == buflen-1)
				return NULL;
			*out = '\0';
			return buffer;
		}
		if (in == '\n')
			break;
		*out++ = in;
		len--;
	}
	*out = '\0';

	return buffer;
}

qbool VFS_COPYPROTECTED(struct vfsfile_s *vf)
{
	assert(vf);
	return vf->copyprotected;
}

/*
=============================================================================

LEGACY FUNCTIONS

=============================================================================
*/

/*
================
FS_FileLength

================
*/
long FS_FileLength (FILE *f)
{
	long pos, end;

	pos = ftell (f);
	fseek (f, 0, SEEK_END);
	end = ftell (f);
	fseek (f, pos, SEEK_SET);

	return end;
}

/*
============
FS_FileBase

============
*/
void FS_FileBase (const char *in, char *out)
{
	const char *start, *end;
	int	length;

	if (!(end = strrchr(in, '.')))
		end = in + strlen(in);

	if (!(start = strrchr(in, '/')))
		start = in;
	else
		start += 1;

	length = end - start;
	if (length < 0)
		strcpy (out, "?empty filename?");
	else if (length == 0)
		out[0] = 0;
	else {
		if (length > 31)
			length = 31;
		memcpy (out, start, length);
		out[length] = 0;
	}
}

/*
============
FS_WriteFile

The filename will be prefixed by the current game directory
============
*/
void FS_WriteFile (char *filename, void *data, int len)
{
	FILE *f;
	char name[MAX_OSPATH];

	snprintf (name, MAX_OSPATH, "%s/%s", fs_gamedir, filename);

	f = fopen (name, "wb");
	if (!f)
	{
		Sys_mkdir (fs_gamedir);
		f = fopen (name, "wb");
		if (!f)
			Sys_Error ("Error opening %s", filename);
	}

	Sys_Printf ("FS_WriteFile: %s\n", name);
	fwrite (data, 1, len, f);
	fclose (f);
}


/*
============
FS_CreatePath

Only used for CopyFile and download
============
*/
void FS_CreatePath(char *path)
{
	char *s, save;

	if (!*path)
		return;

	for (s = path + 1; *s; s++)
	{
#ifdef _WIN32
		if (*s == '/' || *s == '\\')
		{
#else
		if (*s == '/')
		{
#endif
			save = *s;
			*s = 0;
			Sys_mkdir(path);
			*s = save;
		}
	}
}

typedef enum {
	FS_LOAD_HUNK,
	FS_LOAD_TEMP,
	FS_LOAD_HEAP,
} fs_load_memory_t;

// Read and close an open file, appending a zero byte to the data.
static byte *FS_LoadFile(vfsfile_t *f, const char *path, fs_load_memory_t memory, int *file_length)
{
	vfserrno_t err;
	byte *buf;
	char base[32];
	int len;

	if (!f)
		return NULL;
	len = VFS_GETLEN(f);
	if(len == -1) {
		VFS_CLOSE(f);
		return NULL;
	}
	if (file_length)
		*file_length = len;

	// Extract the filename base name for hunk tag.
	COM_FileBase (path, base);

	if (memory == FS_LOAD_HUNK)
	{
		buf = (byte *) Hunk_AllocName (len + 1, base);
	}
	else if (memory == FS_LOAD_TEMP)
	{
		buf = (byte *) Hunk_TempAlloc (len + 1);
	}
	else if (memory == FS_LOAD_HEAP)
	{
		buf = Q_malloc(len + 1);
	}
	else
	{
		Sys_Error ("FS_LoadFile: bad usehunk\n");
		return NULL;
	}

	if (!buf) {
		Sys_Error ("FS_LoadFile: not enough space for %s\n", path);
		return NULL;
	}

	((byte *)buf)[len] = 0;

	VFS_READ(f, buf, len, &err);
	VFS_CLOSE(f);

	return buf;
}

byte *FS_LoadGameHeapFile(const char *path, int *len)
{
	return FS_LoadFile(FS_OpenVFS(path, "rb", FS_GAME), path, FS_LOAD_HEAP, len);
}

vfsfile_t *FS_OpenGameConfig(const char *path, const char **search_path)
{
	// Configs may be added outside the engine while the file cache is active.
	return FS_OpenVFSInternal(path, "rb", FS_GAME, false, search_path);
}

byte *FS_LoadGameConfig(const char *path, const char **search_path)
{
	return FS_LoadFile(FS_OpenGameConfig(path, search_path), path, FS_LOAD_HEAP, NULL);
}

byte *FS_LoadGameHunkFile(const char *path, int *len)
{
	return FS_LoadFile(FS_OpenVFS(path, "rb", FS_GAME), path, FS_LOAD_HUNK, len);
}

byte *FS_LoadGameTempFile(const char *path, int *len)
{
	return FS_LoadFile(FS_OpenVFS(path, "rb", FS_GAME), path, FS_LOAD_TEMP, len);
}

char *FS_NextPath (char *prevpath)
{
	searchpath_t	*s;
	char			*prev;

	if (!prevpath)
		return fs_gamedir;

	prev = fs_gamedir;
	for (s = fs_searchpaths; s ; s = s->next)
	{
		if (s->funcs != &osfilefuncs)
			continue;

		if (prevpath == prev)
			return s->handle;
		prev = s->handle;
	}

	return NULL;
}

/*
===========
FS_UnsafeFilename

Returns true if user-specified path is unsafe
===========
*/
qbool FS_UnsafeFilename(const char* fileName)
{
	return !fileName ||
		!*fileName || // invalid name.
		fileName[1] == ':' ||	// dos filename absolute path specified - reject.
		*fileName == '\\' ||
		*fileName == '/' ||	// absolute path was given - reject.
		strstr(fileName, "..");
}

/* Win32 can open a different name after trimming path components or parsing an NTFS stream. */
qbool FS_HasAmbiguousWindowsPath(const char* name)
{
#ifdef _WIN32
	while (*name) {
		size_t length = strcspn(name, "/\\:");
		const char* end = name + length;

		if (*end == ':' || (length && end[-1] == ' ') || (length > 1 && end[-1] == '.')) {
			return true;
		}
		if (!*end) {
			break;
		}
		name = end + 1;
	}
#else
	(void)name;
#endif
	return false;
}

