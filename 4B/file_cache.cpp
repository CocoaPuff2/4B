#include "file_cache.h"

#include <sys/stat.h> // open, fstat
#include <fcntl.h>    // open
#include <iostream>   // cerr, endl
#include <unistd.h>   // sysconf, close, fstat
#include <sys/mman.h> // mmap, munmap, msync
#include <stdio.h>    // fprintf, perror
#include <string.h>   // memcpy, strdup
#include <strings.h>  // bzero
#include <cstdlib>    // free

FileCache::FileCache( ) {
    init( DEFAULT_FILENAME, DEFAULT_NLINES ); // test.txt and 10 cache lines
}

FileCache::FileCache( string filename, int nLines ) {
    // receives a file name to open and defines # cache lines.
    init( ( filename.empty( ) ) ? "file" : filename, ( nLines <= 0 ) ? DEFAULT_NLINES : nLines );
}

FileCache::~FileCache( ) {
    // ensure all cached pages written back and unmapped
    flush( );

    // free allocated arrays
    if ( entries )
        delete [] entries;

    if ( lines ) {
        // lines themselves should already have been unmapped in flush(), but set check
        delete [] lines;
    }

    // free duplicated filename string if allocated
    if ( filename ) {
        free((void*)filename);
        filename = nullptr;
    }

    if ( fd > 2 )
        close( fd );
}

void FileCache::init( string filename, int nLines ) {
    // open a given file in a read/write mode. if it doesn't exist, create a file.
    // duplicate filename so the member const char* is valid after this function
    this->filename = strdup(filename.c_str());
    fd = open( this->filename, O_RDWR | O_CREAT, (mode_t)0600 );
    if ( fd == -1) {
        cerr << filename << ": opening failed" << endl;
        exit( -1 );
    }

    // instantiate an entry object that serves as cache attributes
    this->nLines = nLines;
    entries = new Entry[nLines];
    victim = nLines - 1;
    page_len = sysconf( _SC_PAGESIZE ); // compute a memory page size.
    cerr << "page length: " << page_len << endl;

    struct stat file_info;
    if ( fstat( fd, &file_info ) == -1 ) {
        cerr << filename << ": error calling fstat" << endl;
        exit( -1 );
    }
    file_len = file_info.st_size; // detect the given file's size.
    cerr << "file length: " << file_len << endl;

    // now create a disk cache
    lines = new char *[nLines];
    for ( int i = 0; i < nLines; i++ ) {
        lines[i] = NULL;
        entries[i].pNumber = -1;
        entries[i].reference = false;
        entries[i].dirty = false;
    }
}

int FileCache::findFreeEntry( ) {
    //  scan entries[] top down to search for available entry.
    for ( int i = 0 ; i < nLines; i++ ) {
        if ( entries[i].pNumber == -1 ) {
            return i;
        }
    }
    return -1;
}

int FileCache::nextVictim( ) {
    // Use the second-chance algorithm
    while ( true ) {
        victim = ( victim + 1 ) % nLines; // circular scan

        if ( !entries[victim].reference ) { // reference == false -> evict
            return victim;
        }
        // give second chance: clear reference and continue
        entries[victim].reference = false;
    }
    // unreachable
    // return -1;
}

void FileCache::writeBack( int victimEntry ) {
    // if entry valid and dirty, write back to file
    if ( victimEntry < 0 || victimEntry >= nLines ) return;

    if ( entries[victimEntry].pNumber != -1 && entries[victimEntry].dirty && lines[victimEntry] != NULL ) {
        if ( msync( lines[victimEntry], page_len, MS_SYNC ) == -1 ) {
            perror("msync failed");
        } else {
            // successful writeback: clear dirty flag
            entries[victimEntry].dirty = false;
        }
    }

    // unmap page if mapped, so the cache line can be reused later on
    if ( lines[victimEntry] != NULL ) {
        if ( munmap( lines[victimEntry], page_len ) == -1 ) {
            perror("munmap failed");
        }
        lines[victimEntry] = NULL;
    }

    // reset entry metadata (mark invalid)
    entries[victimEntry].pNumber = -1;
    entries[victimEntry].reference = false;
    entries[victimEntry].dirty = false;
}

void FileCache::sync( ) {
    for ( int i = 0; i < nLines; i++ )
        writeBack( i );
}

void FileCache::flush( ) {
    for ( int i = 0; i < nLines; i++ ) {
        // write back and unmap (writeBack handles msync+munmap if mapped)
        writeBack( i );

        // ensure entry reset (writeBack already does this but keep safe)
        entries[i].reference = false;
        entries[i].pNumber = -1;
        entries[i].dirty = false;

        if ( lines[i] != NULL ) {
            if ( munmap( lines[i], page_len ) == -1 )
                fprintf( stderr, "%p: munmap failed\n", (void*)lines[i] );
            lines[i] = NULL;
        }
    }
}

int FileCache::getNPages( ) {
    // return the total number of pages that fit a given file
    return file_len / page_len;
}

char *FileCache::readPage( int pNumber ) {
    // check pNumber is within the file length
    if ( pNumber < 0 || pNumber >= getNPages() ) {
        return NULL;
    }
    // locate a valid page (cache hit)
    for ( int i = 0; i < nLines; i++ ) {
        if ( entries[i].pNumber == pNumber ) {
            entries[i].reference = true;
            return lines[i];
        }
    }

    // cache miss: find an invalid page
    int i  = findFreeEntry();

    // if all lines are full, seek for a victim
    if ( i == -1 ) {
        i = nextVictim();
        writeBack( i );
    }

    // read a requested page from disk via mmap
    off_t offset = (off_t)pNumber * page_len;
    lines[i] = (char*) mmap (
            NULL, page_len,
            PROT_READ | PROT_WRITE,
            MAP_SHARED,
            fd, offset
    );

    if ( lines[i] == MAP_FAILED ) {
        perror("mmap failed");
        lines[i] = NULL;
        entries[i].pNumber = -1;
        entries[i].reference = false;
        entries[i].dirty = false;
        return NULL;
    }

    entries[i].pNumber = pNumber;
    entries[i].reference = true;
    entries[i].dirty = false;

    return lines[i];
}

bool FileCache::writePage( int pNumber, char contents[] ) {
    // check pNumber is within the file length and contents is not null
    if ( pNumber < 0 || pNumber >= getNPages() ) {
        return false;
    }

    if ( contents == NULL ) {
        return false;
    }

    // locate a valid page (cache hit)
    for ( int i = 0; i < nLines; i++ ) {
        if ( entries[i].pNumber == pNumber ) {
            // copy contents into the mapped page
            if ( lines[i] == NULL ) {
                // unexpected: try to mmap it
                off_t offset = (off_t)pNumber * page_len;
                lines[i] = (char*) mmap (
                        NULL, page_len,
                        PROT_READ | PROT_WRITE,
                        MAP_SHARED,
                        fd, offset
                );
                if ( lines[i] == MAP_FAILED ) {
                    perror("mmap failed (write hit recovery)");
                    lines[i] = NULL;
                    return false;
                }
            }
            memcpy( lines[i], contents, page_len );
            entries[i].reference = true;
            entries[i].dirty = true;
            return true;
        }
    }

    // cache miss: find an invalid page
    int i = findFreeEntry();
    if ( i == -1 ) {
        i = nextVictim();
        writeBack( i );
    }

    // map the page into the cache slot
    off_t offset = (off_t)pNumber * page_len;
    lines[i] = (char*) mmap (
            NULL, page_len,
            PROT_READ | PROT_WRITE,
            MAP_SHARED,
            fd, offset
    );

    if ( lines[i] == MAP_FAILED ) {
        perror("mmap failed (write)");
        lines[i] = NULL;
        return false;
    }

    // copy new contents into mapped page and mark dirty
    memcpy( lines[i], contents, page_len );

    entries[i].pNumber = pNumber;
    entries[i].reference = true;
    entries[i].dirty = true;

    return true;
}
