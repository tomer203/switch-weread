#include "shelf.hpp"
#include <cassert>
int main() {
    using namespace weread;
    std::vector<IBook> books{{"1","Zebra","张三","",10,30},{"2","中文书名","Alice","",30,0},{"3","Another","李四","",20,100}};
    assert((shelfItems(books,"ALICE",ShelfOrder::Recent,{}) == std::vector<size_t>{1}));
    assert((shelfItems(books,"中文",ShelfOrder::Recent,{}) == std::vector<size_t>{1}));
    assert((shelfItems(books,"",ShelfOrder::Recent,{{"1",50}}) == std::vector<size_t>{0,1,2}));
    assert((shelfItems(books,"",ShelfOrder::Original,{}) == std::vector<size_t>{0,1,2}));
    assert((shelfItems(books,"r",ShelfOrder::Original,{}) == std::vector<size_t>{0,2}));
    assert((shelfItems(books,"",ShelfOrder::Title,{}) == std::vector<size_t>{2,0,1}));
    assert(shelfItems(books,"missing",ShelfOrder::Title,{}).empty());
    assert(moveShelf(3,10,1,0,0)==3);
    assert(moveShelf(7,10,0,1,0)==9);
    assert(moveShelf(8,10,0,0,-1)==0);
    assert(moveShelf(0,0,0,1,1)==0);
    auto* progress = json_loads(R"([{"bookId":"2","progress":67,"updateTime":99},{"bookId":"unknown","progress":50},{"bookId":"1","progress":999}])",0,nullptr);
    updateShelfProgress(books,progress);json_decref(progress);
    assert(books[1].progress==67 && books[1].readTime==99 && books[0].progress==30);
}
