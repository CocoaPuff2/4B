#include "file_cache.h"

#include <sys/stat.h> // open, fstat
#include <fcntl.h>    // open, fstat
#include <iostream>   // cerr, endl
#include <unistd.h>   // sysconf, close, fstat
#include <sys/mman.h> // mmap, mumap, msync
#include <stdio.h>    // fprintf
#include <string.h>   // memcpy
#include <strings.h>  // bzero

FileCache::FileCache( ) {
  init( DEFAULT_FILENAME, DEFAULT_NLINES ); // test.txt and 10 cache lines
}

FileCache::FileCache( string filename, int nLines ) {
  // receives a file name to open and defines # cache lines.
  init( ( filename.empty( ) ) ? "file" : filename, ( nLines <= 0 ) ? DEFAULT_NLINES : nLines );
}

FileCache::~FileCache( ) {
  flush( );
  delete entries;
  if ( fd > 2 )
    close( fd );
}

void FileCache::init( string filename, int nLines ) {
  // open a given file in a read/write mode. if it doesn't exist, create a file.
  this->filename = filename.c_str( );
  fd = open( this->filename, O_RDWR | O_CREAT, (mode_t)0600 );
  if ( fd == -1) {
    cerr << filename << ": openning failed" << endl;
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
  for ( int i = 0; i < nLines; i++ )
    lines[i] = NULL;  
}

int FileCache::findFreeEntry( ) {
  /* implement by yourself */
  // simply scan entries[] from top to down to search for an available entry.
  for (int i = 0 ; i < nLines - 1; i++) {
      if (entries[i].pNumber == -1) {
          return i;
      }
  }
  return -1;
}

int FileCache::nextVictim( ) {
  /* implement by yourself */
  // Use the second-chance algorithm */
  while (true) {
      victim = (victim + 1) % nLines; // circular scan

      if (!entries[victim].reference) { // the reference == false
          return victim; // evict
      }
      // gives second chance
      entries[victim].reference = false;
  }
   // return -1;
}

void FileCache::writeBack( int victimEntry ) {
  /* implement by yourself */

    // to write back to the file make sure to call
    // msync( lines[victimEntry], page_len, MS_SYNC )
    // 1. if entry valid and dirty, write back to file
    if (entries[victimEntry].pNumber != -1 && entries[victimEntry].dirty) {
        if (msync(lines[victimEntry], page_len, MS_SYNC) == -1) {
            perror("msync failed");
        }
    }

    // 2. unmap page, cache line can be reused later on
    // regardless of cleanness, to reuse the same address, release this page with
    // munmap( lines[victimEntry], page_len )
    if (lines[victimEntry] != NULL) {
        if (munmap(lines[victimEntry], page_len) == -1) {
            perror("munmap failed");
        }
        lines[victimEntry] = NULL;
    }

    // 3. reset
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
    writeBack( i );
    entries[i].reference = false;
    entries[i].pNumber = -1;

    if ( lines[i] != NULL ) {
      if ( munmap( lines[i], page_len ) == -1 )
	fprintf( stderr, "%x: munmap failed\n", lines[i] );
    }
  }    
}

int FileCache::getNPages( ) {
  // return the total number of pages that fit a given file
  return file_len / page_len;
}

char *FileCache::readPage( int pNumber ) {
  /* implement by yourself */
  // check pNumber is within the file length
  if (pNumber < 0 || pNumber >= getNPages()) {
      return NULL;
  }
  // locate a valid page
  for (int i = 0; i < nLines; i++) {
      if (entries[i].pNumber == pNumber) {
          entries[i].reference = true;
          return lines[i];
      }
  }

  // if page miss happens
  // find an invalid page
  int i  = findFreeEntry();

  // if all lines are full.
  // seek for a victim
  if (i == -1) {
      i = nextVictim();
      writeBack(i);
  }

  // write back a dirty copy
  // read a requested page from disk
  // cache it and update the entry.
  // return the corresponding line, say line[i] or line[victim]
  off_t offset = pNumber * page_len;
  lines[i] = (char*) mmap (
          NULL, page_len,
          PROT_READ | PROT_WRITE,
          MAP_SHARED,
          fd, offset
          );

  if (lines[i] == MAP_FAILED) {
      perror("mmap failed");
      entries[i].pNumber == -1;
      return NULL;
  }

  entries[i].pNumber = pNumber;
  entries[i].reference = true;
  entries[i].dirty = false;

  return lines[i];
}

bool FileCache::writePage( int pNumber, char contents[] ) {
  /* implement by yourself */
  // check pNumber is within the file length and contents have some characters
  if (pNumber < 0 || pNumber >= getNPages()) {
      return false;
  }

  if (contents == NULL) {
      return false;
  }

  // locate a valid page
  // copy contents[] to the corresponding line[i].
  for (int i = 0; i <nLines; i++) {
      if (entries[i].pNumber == pNumber) {
          memcpy(lines[i], contents, page_len);
          entries[i].reference = false;
          entries[i].dirty = true;
          return true;
      }
  }

  // if page miss happens
  // find an invalid page
  int i = findFreeEntry();
  if (i == -1) {
      i = nextVictim();
      writeBack(i);
  }

  // if all lines are full.
  // seek for a victim
  off_t offset = pNumber * page_len;
  lines[i] = (char*) mmap (
          NULL, page_len,
          PROT_READ | PROT_WRITE,
          MAP_SHARED,
          fd, offset
          );
  // write back a dirty copy
  // read a requested page from disk
  // copy contents[] to lines[victim].
  // update the corresponding entry's attributes
  if (lines[i] == MAP_FAILED) {
      perror("mmap failed");
      return false;
  }

  entries[i].pNumber = pNumber;
  entries[i].reference = pNumber;
  entries[i].pNumber = pNumber;

  return true;
}


