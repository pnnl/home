'''
This is HOME_opt version. In this version, we do not have core, and private caches. 
Assume that cache coherencies will be resolved at L3 cache shared and.
We implement a filter function that will disregard the pipeline for all the hits in L1, and L2 cache. 
Only L2 misses will be passed onto L3 cache. This will hopefully speed up the simulations.
'''

import configparser
from event_recorder import StatsRecorder
from filter import Filter
from llc import Cache
from directory import Directory
from pprint import pprint
import argparse

class system:
    '''Wires up the cache hierarchy (per-core L2 filter + optional directory, shared L3)
    from config.ini and drives every trace access through it.'''
    def __init__(self,config,output_folder,out_filename) -> None:


        self.coreids=config.get("sim_config","coreids").split()
        self.numCPUs=config.getint("sim_config","numCPU")
        filename='{}_stats.csv'.format(out_filename) 
        total_stats='{}_total_stats.json'.format(out_filename) 
        self.recorder=StatsRecorder(filename,total_stats,output_folder)
        self.filter_function=config.getint("Filter_function","filter_function")
        linesize=config.getint("L3_cache","linesize")
        

        print("#######  Initializing  #######")
        if self.numCPUs==0:
            print("Number of CPUs found is zero. Please recheck the system config.")
        #intialize the number of cores and then the private caches
        print("CPU core ids are:", self.coreids)

        if self.filter_function:
            print("Filter function detected, Accesses will be filtered out based on L2 cache size. L2 is assumed to be private cache.")
            filter_size=config.getint("Filter_function","capacity")
            filter_assoc=config.getint("Filter_function","assoc")
            filter_latency=config.getint("Filter_function","access_latency")
            filter_cpus=config.getint("Filter_function","num_L2_caches")
            filter_dir=config.getint("Filter_function","dir")
            directory=None
            if(filter_dir==0):
                directory=None
            else:
                directory=Directory("Dir",self.coreids)   
                print("Directory initialized for the filter function. Coherency will be considered.") 
            self.filter=Filter(self.coreids,filter_size*1024,filter_assoc,linesize,filter_latency,self.recorder,directory)
            print(self.filter)
            pprint(vars(self.filter))
        else:
            print("Filter function absent. A simple L3 cache is assumed.")

        L3cache_size=config.getint("L3_cache","capacity",fallback=1024*1024816)
        L3_associativty=config.getint("L3_cache","assoc",fallback=16)
        #linesize=config.getint("L3_cache","linesize")
        l3_access_latency=config.getint("L3_cache","access_latency")
        L3_banks=config.getint("L3_cache","banks")
        self.L3=Cache("L3",0,L3cache_size*1024*1024,linesize,L3_associativty,self.recorder,l3_access_latency,L3_banks)
        #pprint(vars(self.L3))
        print("succesfully initialized")
        #print("L3_cache_size and L2 cache size is:",self.L3.size, self.filter.size)

    def operation(self,address, timestamp, lc, id, ip):
        '''Process one trace record. lc==10 means a discarded/invalid sample (never
        reaches any cache); lc==90 is a store; lc in {0,1,2} is a load (constant/strided/
        irregular stride). When the L2 filter is enabled, request_filter() may return
        None (filtered hit), a single [ip,lc,addr,id,time,read] packet (miss), or a pair
        of packets (miss + writeback of the evicted dirty line) - each gets forwarded to L3.'''
        if(lc==10):
            self.recorder.update_total_stats("T00_discarded")
            return None
        elif(lc==90):
            read=0
        else:
            #lc=0,1,2, constant load, strided or irregular load
            read=1
        #print(ip,lc,hex(address),timestamp)
        if(self.filter_function):
            result=self.filter.request_filter(ip,lc,address,id,timestamp,read)
            if result is None:
                #print("Returned None")
                pass
            elif isinstance(result, list) and len(result) == 2 and all(isinstance(item, list) for item in result):
                #print("Returned a list of two lists")
                # Process the two lists separately
                list1, list2 = result
                #print("List 1:", list1)
                #print("List 2:", list2)
                #packet=[ip,lc,address,id,time+self.latency,read]
                #Print L3 accesses to an excel file...
                self.L3.operation(list1[0],list1[1],list1[2],list1[3],list1[4],list1[5])
                self.L3.operation(list2[0],list2[1],list2[2],list2[3],list2[4],list2[5])
                #print(list2[0],list2[1],hex(list2[2]),list2[4])
                #print(list2[0],list2[1],hex(list2[2]),list2[4])
            elif isinstance(result, list):
                #print("Returned a single list")
                # Process the list
                #print("List:", result)
                #print(result[0],result[1],hex(result[2]),result[3],result[4],result[5])
                
                self.L3.operation(result[0],result[1],result[2],result[3],result[4],result[5])
                #self.L3.operation()
                #self.L3.operation()

            else:
                print("Returned an unknown type")     
                
        else:
            result_L3=self.L3.operation(ip,lc,address,id,timestamp,read)

        


def main():
    '''CLI entry point: build the `system` from config.ini, then stream a MemGaze trace
    (TRACE: <IP> <LoadClass/Store> <Addrs> <CPU> <time> <sampleID> <DSO_id>) through it
    one line at a time, timestamp-shifted so the first record starts at time 0.'''
    parser=argparse.ArgumentParser(description="python3 main.py --input --outputfolder --filename")
    parser.add_argument('--input', type=str, help='The input trace file along with its full folder location.')
    parser.add_argument('--outfolder', type=str, default='default_value', help='location where you want to place output files in.')
    parser.add_argument('--filename', type=str, default='default_value', help='Prefix name of the output files.')
    # Parse the command-line arguments
    args = parser.parse_args()

    # Access the arguments
    print('Input files is:', args.input)
    print('Output folder location is:', args.outfolder)
    print('Output Filename is:', args.filename)
    file_open=args.input
    output_folder=args.outfolder
    out_file_name=args.filename


    
    
    configs=configparser.ConfigParser(inline_comment_prefixes=";")
    configs.read("config.ini")
    sys=system(configs,output_folder,out_file_name)
    

    header_line = "TRACE: <IP> <LoadClass/Store> <Addrs> <CPU> <time> <sampleID> <DSO_id>"
    with open(file_open) as f:
       
        for line in f:
            if line.strip() == header_line:
                break
        
        #time=0      #Starts with 0
        # Read the first line after the header
        first_line = f.readline().strip()
        
        #if first_line:
        parts = first_line.split()
        #parts=first_line.split()
        ip = parts[0]
        # Extract the memory address from the third field of the TRACE line, convert it from hexadecimal to decimal, and assign it to the variable 'address'
        load_store_class=int(parts[1])
        address = int(parts[2], 16)
        # Extract the timestamp from the fifth field of the TRACE line and assign it to the variable 'timestamp'
        cpu=(parts[3])
        init_timestamp = float(parts[4])
        # Print the timestamp, address, and IP address for the current line
        #print(f'Timestamp: {0}, Load/store: {load_store_class}, Address: {address}, CPU:{cpu} IP: {ip}')
        sys.operation(address=address, timestamp=0, lc=load_store_class, id=cpu, ip=ip)
        #next(f)
    
        #next(f)
        for line in f:
            # Check if the line starts with the string 'TRACE:'
            #if line.startswith('TRACE:'):
            # Split the line into parts using whitespace as the delimiter
            parts = line.split()
            # Extract the IP address from the second field of the TRACE line and assign it to the variable 'ip'
            ip = parts[0]
            # Extract the memory address from the third field of the TRACE line, convert it from hexadecimal to decimal, and assign it to the variable 'address'
            load_store_class=int(parts[1])
            address = int(parts[2], 16)
            # Extract the timestamp from the fifth field of the TRACE line and assign it to the variable 'timestamp'
            cpu=(parts[3])
            timestamp = float(parts[4])-init_timestamp
            # Print the timestamp, address, and IP address for the current line
            #print(f'Timestamp: {timestamp}, Load/store: {load_store_class}, Address: {address}, CPU:{cpu} IP: {ip}')
            sys.operation(address=address, timestamp=timestamp, lc=load_store_class, id=cpu, ip=ip)

    sys.recorder.save_total_stats()
    sys.recorder.save_to_file()


if __name__ == "__main__":
    main()
