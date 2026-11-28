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

#ifndef __FS_H__
#define __FS_H__

/*
=============================================================================

VARIABLES

=============================================================================
*/

extern char fs_gamedir[MAX_OSPATH];

/*
=============================================================================

FUNCTION PROTOTYPES

=============================================================================
*/

void FS_InitFilesystem (void);
extern char com_gamedirfile[];
void FS_ShutDown(void);
long FS_FileLength (FILE *f);
void FS_FileBase (const char *in, char *out);
#define COM_FileBase FS_FileBase // ezquake compatibility

void FS_WriteFile (char *filename, void *data, int len);

byte *FS_LoadGameTempFile (const char *path, int *len);
byte *FS_LoadGameHunkFile (const char *path, int *len);
void FS_CreatePath (char *path);
char *FS_NextPath (char *prevpath);
qbool FS_SetGamedir (char *dir, qbool force);

qbool FS_UnsafeFilename(const char* name);
qbool FS_HasAmbiguousWindowsPath(const char* name);

// Virtual file interface and path modes.
typedef enum {
	VFSERR_NONE,
	VFSERR_EOF
} vfserrno_t;

typedef struct vfsfile_s {
	int (*ReadBytes) (struct vfsfile_s *file, void *buffer, int bytestoread, vfserrno_t *err);
	int (*WriteBytes) (struct vfsfile_s *file, const void *buffer, int bytestowrite);
	int (*Seek) (struct vfsfile_s *file, unsigned long pos, int whence);	// Returns 0 on sucess, -1 otherwise
	unsigned long (*Tell) (struct vfsfile_s *file);
	unsigned long (*GetLen) (struct vfsfile_s *file);	// Could give some lag
	void (*Close) (struct vfsfile_s *file);
	void (*Flush) (struct vfsfile_s *file);
	qbool seekingisabadplan;
	qbool copyprotected;							// File found was in a pak
} vfsfile_t;

typedef enum
{
	FS_NONE_OS, // FIXME: probably must be removed, as not so secure...
				// Opened with OS functions (no paks).
				// filename.

	FS_GAME_OS, // Opened with OS functions (no paks).
				// fs_basedir/fs_gamedirfile/filename.

	FS_GAME,	// Searched on path as filename, including packs.

	FS_BASE_OS,	// Opened with OS functions (no paks).
				// fs_basedir/filename.

	FS_ANY		// That slightly evil, derived from ezquake.
				// 1) FS_GAME.
				// 2) FS_NONE_OS.
} relativeto_t;

// mostly analogs for stdio functions
void 			VFS_CLOSE  (struct vfsfile_s *vf);
unsigned long	VFS_TELL   (struct vfsfile_s *vf);
unsigned long	VFS_GETLEN (struct vfsfile_s *vf);
int				VFS_SEEK   (struct vfsfile_s *vf, unsigned long pos, int whence);
int				VFS_READ   (struct vfsfile_s *vf, void *buffer, int bytestoread, vfserrno_t *err);
int				VFS_WRITE  (struct vfsfile_s *vf, const void *buffer, int bytestowrite);
void			VFS_FLUSH  (struct vfsfile_s *vf);
// return null terminated string
char		   *VFS_GETS   (struct vfsfile_s *vf, char *buffer, int buflen);
qbool			VFS_COPYPROTECTED(struct vfsfile_s *vf);

vfsfile_t *FS_OpenVFS(const char *filename, char *mode, relativeto_t relativeto);
qbool FS_FormatOSPath(char *out, size_t size, const char *format, ...);

#endif /* !__FS_H__ */
