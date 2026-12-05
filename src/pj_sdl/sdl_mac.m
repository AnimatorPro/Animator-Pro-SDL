#import <Foundation/Foundation.h>
#import <Foundation/NSFileManager.h>
#import <Foundation/NSString.h>
#include <SDL3/SDL_filesystem.h>

#include <errno.h>
#include <string.h>
#include <sys/stat.h>

#include "errcodes.h"
#include "pj_sdl.h"


// ======================================================================
const char* pj_sdl_mac_bundle_path() {
	static const char resource_path[PATH_MAX] = {0};

	#ifdef IS_BUNDLE
	static NSString* resource_path = nil;
	if (!resource_path) {
		resource_path = [[NSBundle mainBundle] resourcePath];
	}
	snprintf(resource_path, PATH_MAX, [resource_path UTF8String]);
	#endif

	return resource_path;
}


// ----------------------------------------------------------------------
const char* mac_preferences_path() {
	static NSString* preferences_path = nil;

	fprintf(stderr, "SDL PATHS:\n\\t+ Base: %s\n\t+ Prefs: %s\n\n",
			SDL_GetBasePath(),
			SDL_GetPrefPath("skeletonheavy", "vpaint"));

	if (!preferences_path) {
		NSFileManager* file_manager = [NSFileManager defaultManager];
		NSURL* result_url			= [file_manager URLForDirectory:NSApplicationSupportDirectory
												   inDomain:NSUserDomainMask
										  appropriateForURL:nil
													 create:NO
													  error:nil];

		result_url = [result_url URLByAppendingPathComponent:@"com.vpaint.animator-pro"];

		if (![file_manager createDirectoryAtURL:result_url withIntermediateDirectories:YES attributes:nil error:nil])
		{
			NSLog(@"Unable to create directory: %s.", [[result_url path] UTF8String]);
		}
		else {
			preferences_path = [result_url path];
		}
	}

	if (preferences_path) {
		return [preferences_path UTF8String];
	}

	return ".";
}


// ----------------------------------------------------------------------
Errcode pj_trash_file_to(const char* utf8_path, char* trashed_path, size_t trashed_size)
{
	if (trashed_path != NULL && trashed_size > 0) {
		trashed_path[0] = '\0';
	}
	if (utf8_path == NULL || utf8_path[0] == '\0') {
		return Err_no_file;
	}

	struct stat st;
	if (lstat(utf8_path, &st) != 0) {
		return (errno == EACCES) ? Err_access : Err_no_file;
	}

	Errcode err = Success;
	@autoreleasepool {
		NSString* path = [NSString stringWithUTF8String:utf8_path];
		if (path == nil) {
			return Err_file_name_err;
		}
		NSURL* url		  = [NSURL fileURLWithPath:path];
		NSURL* result_url = nil;
		NSError* error	  = nil;

		if ([[NSFileManager defaultManager] trashItemAtURL:url
										  resultingItemURL:&result_url
													 error:&error])
		{
			if (trashed_path != NULL && trashed_size > 0 && result_url != nil) {
				const char* rp = [[result_url path] UTF8String];
				if (rp != NULL && strlen(rp) < trashed_size) {
					strcpy(trashed_path, rp);
				}
			}
		} else if ([[error domain] isEqualToString:NSCocoaErrorDomain]) {
			switch ([error code]) {
				case NSFileNoSuchFileError:
				case NSFileReadNoSuchFileError:
					err = Err_no_file;
					break;
				case NSFeatureUnsupportedError: /* the volume has no Trash */
					err = Err_no_trash;
					break;
				case NSFileWriteNoPermissionError:
				case NSFileReadNoPermissionError:
					err = Err_access;
					break;
				case NSFileWriteVolumeReadOnlyError:
					err = Err_write_protected;
					break;
				default:
					err = Err_nogood;
					break;
			}
		} else {
			err = Err_nogood;
		}
	}
	return err;
}

// ----------------------------------------------------------------------
Errcode pj_trash_file(const char* utf8_path)
{
	return pj_trash_file_to(utf8_path, NULL, 0);
}
